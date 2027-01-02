/* Convert a chosen wall clock to a fixed RTC deadline once in the
 * editor. Never follow TOT jumps while waiting for a recording.
 * Only the UI thread publishes the recording worker's snapshot. */
#include "player.h"
#include "schedule.h"
#include <time.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <sys/stat.h>

typedef struct {
    char magic[8];
    uint32_t generation,sum;
    Booking slot[TIMER_COUNT];
} Book;
_Static_assert(sizeof(Book)==112,"timer database layout");
static const char *const files[]={LOGDIR "/TMR121A.DAT",LOGDIR "/TMR121B.DAT"};
static const char *const legacy[]={LOGDIR "/TMR119A.DAT",LOGDIR "/TMR119B.DAT"};
static Book book;
static int current=-1,armed=-1,status;
static bool dirty,running,finishing,conflict,blocked[2];
static uint64_t sampled;
static int64_t lastTime;
static unsigned clip;
/* One main-thread submission at a time. The disk worker writes only a
 * private snapshot. The player publishes it after joining the worker. */
static Book staged;
static bool pending,stagedOK;
static int stagedIndex,reply;
static unsigned editedSlot;

static uint32_t checksum(Book b){
    b.sum=0;
    uint32_t sum=0x4d31;
    const unsigned char *p=(const unsigned char*)&b;
    for(unsigned i=0;i<sizeof(b);i++)sum=sum*33+p[i];
    return sum;
}
static bool valid(Booking b){
    if(!b.ch)return !b.start && !b.end && !b.clock;
    if(b.clock && (b.clock<TV_BIAS-86400 || b.clock>TV_BIAS+86400))return false;
    int off=timer_offset(b.clock);
    return b.ch>=13 && b.ch<=62 && b.start>0 && b.end<=INT64_MAX-86400 &&
           b.end>b.start && b.end-b.start<86400 && !((b.start+off)%60) && !((b.end+off)%60);
}
static bool collision(const Book *b,unsigned i,Booking value){
    if(!value.ch)return false;
    for(unsigned j=0;j<TIMER_COUNT;j++){
        Booking other=b->slot[j];
        if(i!=j && other.ch && value.start<other.end && other.start<value.end)return true;
    }
    return false;
}
static bool read_file(int index,Book *b,bool old,bool *found){
    FILE *f=fopen(old?legacy[index]:files[index],"rb");
    if(!f){
        if(errno!=ENOENT){
            if(found)*found=true;
            if(!old)blocked[index]=true;
        }
        return false;
    }
    if(found)*found=true;
    bool full=fread(b,1,sizeof(*b),f)==sizeof(*b);
    /* Do not replace an unrelated file at a reserved path. */
    bool ok=full && fgetc(f)==EOF && !ferror(f);
    if(fclose(f))ok=false;
    bool other=memcmp(b->magic,old?"DSTMR19":"DSTMR21",8)!=0;
    if(!old)blocked[index]=other;
    if(!ok || other || b->sum!=checksum(*b))return false;
    for(unsigned i=0;i<TIMER_COUNT;i++)
        if((old && b->slot[i].clock) || !valid(b->slot[i]) || collision(b,i,b->slot[i]))return false;
    return true;
}
void timer_load(void){
    book=(Book){.magic="DSTMR21"};
    bool found=false;
    blocked[0]=blocked[1]=false;
    current=armed=-1;
    dirty=running=finishing=conflict=false;
    status=T_OK;clip=0;lastTime=0;sampled=0;pending=false;reply=T_OK;
    for(int i=0;i<2;i++){
        Book b={0};
        if(read_file(i,&b,false,&found) && (current<0 || b.generation>book.generation)){
            current=i;book=b;
        }
    }
    /* Never resurrect a cancelled legacy timer when a new-format
     * snapshot exists. Import only if BOTH new paths are absent. */
    if(!found){
        for(int i=0;i<2;i++){
            Book b={0};
            if(read_file(i,&b,true,NULL) && (current<0 || b.generation>book.generation)){
                current=i;book=b;
            }
        }
        if(current>=0){
            memcpy(book.magic,"DSTMR21",8);current=-1;
        }
    }else if(current<0 || blocked[0] || blocked[1])status=T_WRITE;
}
static int destination(void){return current==0 || (current<0 && blocked[0])?1:0;}
static bool write_snapshot(Book *value,int index){
    if(blocked[index])return false;
    Book copy=*value;
    if(mkdir(LOGDIR,0777) && errno!=EEXIST)return false;
    copy.generation++;
    copy.sum=checksum(copy);
    FILE *f=fopen(files[index],"wb");
    if(!f)return false;
    bool ok=fwrite(&copy,1,sizeof(copy),f)==sizeof(copy);
    Book check={0};
    if(fclose(f) || !ok || !read_file(index,&check,false,NULL) || memcmp(&copy,&check,sizeof(copy)))return false;
    *value=copy;return true;
}
static void publish_book(Book value,int index){
    book=value;current=index;dirty=false;lastTime=0;
}
static bool save(Book copy){
    if(pending || rec_busy())return false;
    int index=destination();
    if(!write_snapshot(&copy,index))return false;
    publish_book(copy,index);return true;
}
static int validate(unsigned i,Booking b,int64_t now){
    if(i>=TIMER_COUNT || armed>=0 || pending || !valid(b) || (b.ch && (now<=0 || b.start<=now)))return T_BAD;
    return collision(&book,i,b)?T_OVERLAP:T_OK;
}
int timer_set(unsigned i,Booking b,int64_t now){
    int e=validate(i,b,now);if(e)return e;
    Book copy=book;copy.slot[i]=b;
    if(!save(copy))return T_WRITE;
    status=T_OK;
    return T_OK;
}
int timer_submit(unsigned i,Booking b,int64_t now){
    int e=validate(i,b,now);if(e)return e;
    if(rec_busy())return T_WRITE;
    staged=book;staged.slot[i]=b;editedSlot=i;
    stagedOK=false;stagedIndex=destination();pending=true;
    return T_OK;
}
bool timer_pending(void){return pending;}
void timer_io(void){stagedOK=write_snapshot(&staged,stagedIndex);}
static void log_slot(unsigned i,int64_t now){
    Booking b=book.slot[i];
    if(!b.ch)return;
    time_t at=b.start+timer_offset(b.clock);
    struct tm wall={0};localtime_r(&at,&wall);
    log_event("TIMER_PLAN id=%u ch=%u clock=%s offset_s=%ld rtc=%lu start_rtc=%lu wait_s=%ld duration_s=%lu "
              "end_rtc=%lu scheduled=%04d-%02d-%02dT%02d:%02d",
              i+1,(unsigned)b.ch,b.clock?"TV":"RTC",(long)timer_offset(b.clock),
              (unsigned long)now,(unsigned long)b.start,(long)(b.start-now),(unsigned long)(b.end-b.start),
              (unsigned long)b.end,wall.tm_year+1900,wall.tm_mon+1,wall.tm_mday,wall.tm_hour,wall.tm_min);
}
void timer_log_plan(void){
    if(timer_next()<0)return;
    int64_t now=time(NULL);
    for(unsigned i=0;i<TIMER_COUNT;i++)log_slot(i,now);
}
void timer_commit(void){
    if(!pending)return;
    if(stagedOK)publish_book(staged,stagedIndex);
    reply=status=stagedOK?T_OK:T_WRITE;
    log_event("TIMER_EDIT id=%u ch=%u saved=%u",editedSlot+1,(unsigned)staged.slot[editedSlot].ch,stagedOK);
    if(stagedOK)log_slot(editedSlot,time(NULL));
    pending=false;
}
int timer_reply(void){return reply;}
bool timer_locked(void){return armed>=0 || pending || rec_busy();}
Booking timer_item(unsigned i){return i<TIMER_COUNT?book.slot[i]:(Booking){0};}
int timer_status(void){return status;}
unsigned timer_clip(void){return clip;}
bool timer_active(void){return running;}
bool timer_waiting(unsigned ch){return !running && armed>=0 && book.slot[armed].ch==ch;}
int timer_next(void){
    int next=-1;
    for(int i=0;i<TIMER_COUNT;i++)if(book.slot[i].ch &&
       (next<0 || book.slot[i].start<book.slot[next].start))next=i;
    return next;
}
/* Calico's tick base may restart between the menu and a new run. */
static int64_t rtc(uint64_t tick){
    if(!lastTime || tick<sampled || tick-sampled>=LIVE_TPS/5){
        lastTime=(int64_t)time(NULL);sampled=tick;
    }
    return lastTime;
}
bool timer_near(void){
    int i=timer_next();
    if(i<0)return false;
    int64_t now=rtc(stream_ticks());
    return now>0 && book.slot[i].start<=now+TIMER_LEAD;
}
static void discard(int i,int why){
    book.slot[i]=(Booking){0};dirty=true;status=why;
    if(i==armed){armed=-1;running=finishing=false;}
    conflict=false;
}
static void expire(int64_t now,bool report){
    for(int i=0;i<TIMER_COUNT;i++)if(book.slot[i].ch && book.slot[i].end<=now && i!=armed){
        if(report)log_event("TIMER_MISSED id=%d ch=%u conflict=%u",i+1,(unsigned)book.slot[i].ch,conflict);
        discard(i,T_MISSED);
    }
}
void timer_idle(void){
    if(timer_next()>=0)expire(rtc(stream_ticks()),false);
    if(dirty && !save(book)){status=T_WRITE;dirty=false;}
}
unsigned timer_arm(void){
    if(!timer_near())return 0;
    armed=timer_next();
    return book.slot[armed].ch;
}
/* Also covers an allocation or SD failure before a log was opened. */
void timer_reset_arm(void){
    if(armed>=0)discard(armed,T_FAILURE);
}
void timer_aborted(void){
    if(armed<0)return;
    log_event("TIMER_ABORT id=%d ch=%u",armed+1,(unsigned)book.slot[armed].ch);
    timer_reset_arm();
}
void timer_result(unsigned ch){
    if(armed<0 || book.slot[armed].ch!=ch)return;
    if(!running){
        log_event("TIMER_CANCEL id=%d ch=%u before_start=1",armed+1,ch);
        discard(armed,T_CANCEL);return;
    }
    RecView v=rec_result();clip=v.number;
    int why=v.state!=REC_SAVED?T_FAILURE:finishing?T_SAVED:T_CANCEL;
    log_event("TIMER_END id=%d ch=%u file=%06u seconds=%u result=%s rec_state=%u",
              armed+1,ch,clip,v.seconds,why==T_SAVED?"SAVED":why==T_CANCEL?"STOPPED":"ERROR",v.state);
    discard(armed,why);
}
/* 0 = keep playing, channel = use normal retune, -1 = drain and return.
 * A timer never toggles a user's manual recording. */
int timer_service(unsigned ch,bool primed,uint64_t tick){
    if(pending || (armed<0 && timer_next()<0))return 0;
    if(lastTime && tick>=sampled && tick-sampled<LIVE_TPS/5)return 0;
    int64_t now=rtc(tick);
    if(running){
        if(!rec_busy()){timer_result(ch);return 0;}
        if(now<book.slot[armed].start || now>=book.slot[armed].end){
            finishing=now>=book.slot[armed].end && rec_timer_stop();
            return -1;
        }
        return 0;
    }
    if(now<=0)return 0;
    expire(now,true);
    int i=armed<0?timer_next():armed;
    if(i<0)return 0;
    Booking b=book.slot[i];
    if(now>=b.end){
        log_event("TIMER_MISSED id=%d ch=%u conflict=%u",i+1,(unsigned)b.ch,conflict);
        discard(i,T_MISSED);return 0;
    }
    if(b.start>now+TIMER_LEAD)return 0;
    if(rec_busy()){
        if(!conflict)log_event("TIMER_BUSY id=%d ch=%u manual=1",i+1,(unsigned)b.ch);
        conflict=true;return 0;
    }
    armed=i;
    if(ch!=b.ch){
        log_event("TIMER_SWITCH id=%d from=%u ch=%u lead_s=%ld",i+1,ch,(unsigned)b.ch,(long)(b.start-now));
        return (int)b.ch;
    }
    if(now<b.start || !primed)return 0;
    running=rec_timer_start((unsigned)i+1);
    log_event("TIMER_BEGIN id=%d ch=%u late_s=%ld remaining_s=%ld ok=%u clock=%s rtc=%lu start_rtc=%lu end_rtc=%lu",
              i+1,ch,(long)(now-b.start),(long)(b.end-now),running,b.clock?"TV":"RTC",
              (unsigned long)now,(unsigned long)b.start,(unsigned long)b.end);
    if(!running)discard(i,T_FAILURE);
    return 0;
}
