#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "player.h"
#include "schedule.h"

static char logpath[80];
static int io_error;
static unsigned seq;
static long expected_size;
static uint64_t epoch;
static Report *ui;

static void sd_fail(void) { if (!io_error) io_error = errno ? errno : EIO; }
bool log_ok(void) { return !io_error; }

static void create_log(Report *r) {
    if (mkdir(LOGDIR,0777) && errno != EEXIST) { sd_fail(); return; }
    for (unsigned n=1; n<=999999; ++n) {
        snprintf(logpath,sizeof(logpath),LOGDIR "/AV%06u.LOG",n);
        struct stat st;
        if (!stat(logpath,&st)) continue;
        if (errno != ENOENT) { sd_fail(); return; }
        int fd = open(logpath,O_WRONLY|O_CREAT|O_EXCL,0666);
        if (fd < 0) {
            if (errno == EEXIST) continue;
            sd_fail(); return;
        }
        r->number = n;
        errno = 0;
        if (close(fd)) sd_fail();
        return;
    }
    io_error = EEXIST;
}

/* Keep the diagnostic log in RAM, including errors, until both
 * sound channels have stopped. Reserve the startup plus the most recent
 * samples. A very long session still has its original and final totals. */
enum { ROW_SIZE=896, KEEP_START=16, KEEP_TAIL=512, RAM_ROWS=KEEP_START+KEEP_TAIL, KEEP_RECORDING=128 };
typedef struct {
    uint64_t stamp;
    char text[ROW_SIZE];
} Deferred;
/* The receiver setup bytes are used only through send_runtime().
 * Reuse their memory for the log queue after entering begin_live(). */
typedef union {
    uint32_t setup[0xb1200/4];
    Deferred rows[RAM_ROWS+KEEP_RECORDING];
} ReceiverWork;
_Static_assert(sizeof(ReceiverWork)==0xb1200,"keep receiver scratch size");
static ReceiverWork *scratch;
#define queue (scratch->rows)
static bool buffering;
static unsigned queued,retained;
static char sd_buffer[8192];

static void hold_log(void) {
    if(buffering || !log_ok())return;
    log_event("BUFFER_BEGIN ch=%u policy=flush_after_stop keep_first=%u keep_last=%u",
              ui->channel,KEEP_START,KEEP_TAIL);
    if(log_ok()) {
        queued=retained=0;
        buffering=true;
    }
}
static unsigned index_of(unsigned i) {
    return i<KEEP_START?i:KEEP_START+((i-KEEP_START)%KEEP_TAIL);
}
static void put_record(FILE *f,uint64_t stamp,const char *msg) {
    int written=fprintf(f,"%03u +%03u%06u us  %s\r\n",++seq,
                        (unsigned)(stamp/1000000),(unsigned)(stamp%1000000),msg);
    if(written<0 || ferror(f))sd_fail();
    else expected_size+=written;
}
static void close_log(FILE *f) {
    if(fflush(f) || ferror(f))sd_fail();
    if(fclose(f))sd_fail();
}
void log_event(const char *fmt, ...) {
    if(io_error)return;
    uint64_t stamp=now_us()-epoch;
    char tmp[ROW_SIZE];
    Deferred *row=buffering?&queue[index_of(queued)]:NULL;
    /* Preserve important rows evicted by periodic stats. This uses the
     * unused part of the receiver scratch space, never the SD during play. */
    if(row && queued>=RAM_ROWS &&
       (!strncmp(row->text,"REC_BEGIN ",10) || !strncmp(row->text,"REC_END ",8) ||
        !strncmp(row->text,"REC_GAP ",8) || !strncmp(row->text,"REC_META ",9) ||
        (!strncmp(row->text,"RX_",3) && strncmp(row->text,"RX_OBS ",7)) ||
        !strncmp(row->text,"EPG_GENRE ",10) || !strncmp(row->text,"REC_FILE ",9) || !strncmp(row->text,"REC_TXT ",8) || !strncmp(row->text,"TIMER_",6))){
        queue[RAM_ROWS+(retained%KEEP_RECORDING)]=*row;
        ++retained;
    }
    char *buf=row?row->text:tmp;
    va_list ap;
    va_start(ap,fmt);
    int size=vsnprintf(buf,ROW_SIZE,fmt,ap);
    va_end(ap);
    if(size<0 || size>=ROW_SIZE){io_error=EOVERFLOW;return;}
    if(row) {
        row->stamp=stamp;
        ++queued;
        return;
    }
    errno=0;
    FILE *f=fopen(logpath,"ab");
    if(!f){sd_fail();return;}
    put_record(f,stamp,buf);
    close_log(f);
}
static void flush_log(void) {
    if(!buffering)return;
    buffering=false;
    if(!log_ok())return;
    uint64_t start=now_us();
    unsigned dropped=queued>RAM_ROWS?queued-RAM_ROWS:0;
    unsigned kept=retained<KEEP_RECORDING?retained:KEEP_RECORDING;
    errno=0;
    FILE *f=fopen(logpath,"ab");
    if(!f){sd_fail();return;}
    setvbuf(f,sd_buffer,_IOFBF,sizeof(sd_buffer));
    for(unsigned i=0;i<queued && log_ok();++i) {
        if(i==KEEP_START && dropped) {
            for(unsigned j=retained-kept;j<retained && log_ok();j++){
                Deferred *r=&queue[RAM_ROWS+j%KEEP_RECORDING];
                put_record(f,r->stamp,r->text);
            }
            if(!log_ok())break;
            i+=dropped;
            char hint[76];
            snprintf(hint,sizeof(hint),"BUFFER_ROLL omitted=%u protected=%u",dropped-kept,kept);
            put_record(f,queue[index_of(i)].stamp,hint);
            if(!log_ok())break;
        }
        Deferred *row=&queue[index_of(i)];
        put_record(f,row->stamp,row->text);
    }
    close_log(f);
    unsigned elapsed=(unsigned)(now_us()-start);
    if(log_ok())log_event("BUFFER_END stored=%u omitted=%u flush_us=%u",
                            queued-dropped+kept,dropped-kept,elapsed);
    queued=0;
}
static void verify_log(void) {
    if (!log_ok()) return;
    errno=0;
    struct stat st;
    if (stat(logpath,&st) || st.st_size!=expected_size) { sd_fail(); return; }
    FILE *f=fopen(logpath,"rb");
    if (!f) { sd_fail(); return; }
    char buf[160];
    long offset=expected_size>(long)sizeof(buf)-1 ? expected_size-(long)sizeof(buf)+1 : 0;
    size_t len=expected_size-offset;
    buf[len]=0;
    if (fseek(f,offset,SEEK_SET)!=0 || fread(buf,1,len,f)!=len ||
        !strstr(buf," END status=")) sd_fail();
    if (fclose(f)) sd_fail();
}

static uint32_t crc32(const uint8_t *in, unsigned len) {
    static uint32_t table[256];
    if (!table[1]) {
        for (unsigned i=0;i<256;i++) {
            uint32_t t=i;
            for (unsigned k=0;k<8;k++) t=(t>>1)^((t&1)?0xedb88320u:0);
            table[i]=t;
        }
    }
    uint32_t x = 0xffffffff;
    while (len--) x=(x>>8)^table[(x^*in++)&255];
    return ~x;
}


/* One fixed card revision. The two tuner data sets are read from the
 * physical card into RAM and checked as a whole before allowing C5. */
#define images (scratch->setup)

static bool verified, interrupted, clock_fault;
static uint64_t control_start;
static unsigned reads,writes,blocks;
static unsigned failed_addr;
static const char *const names[]={
    "MENU","CHECK","LOAD","START","UPLOAD","TUNE","CAPTURE","CANDIDATE_AV",
    "INCONCLUSIVE","NO_LOCK","NO_CARD","NO_SESSION","NOT_UNSJ_REV0",
    "PROTOCOL_ERROR","CANCELLED","SD_ERROR","CLOCK_ERROR",
    "BLACK_SILENT","VIDEO_ONLY","AUDIO_ONLY","PLAYBACK_STOPPED"
};
static bool stop(void) {
    if (user_stop()) interrupted=true;
    return interrupted || clock_fault || !log_ok();
}
static bool pause_us(unsigned us) {
    // Animate inside an existing hardware wait. Its original deadline
    // and stop/clock safeguards still apply. Never pump the UI during AV.
    uint64_t begin=us>=15000?now_us():0;
    if(us>=15000 && remote_progress()){
        for(unsigned j=0;j<19;j++){
            uint64_t elapsed=now_us()-begin;
            if(elapsed>=us)return true;
            unsigned remaining=us-(unsigned)elapsed;
            if(remaining<=16667 || j==18){us=remaining;break;}
            if(!delay_us(16667)){us=0;break;}
            if(!remote_progress()){
                elapsed=now_us()-begin;
                if(elapsed>=us)return true;
                us-=(unsigned)elapsed;break;
            }
        }
    }
    if (us && delay_us(us)) return true;
    if (!stop()) {
        clock_fault=true;
        log_event("CLOCK_STOP stage=%s delay_us=%u",ui->stage,us);
    }
    return false;
}
static bool step(const char *name,unsigned pct) {
    ui->stage=name;
    ui->percent=pct;
    show_step(name,pct);
    if(stop())return false;
    if (now_us()-control_start>6000000ULL) {
        log_event("CONTROL_TIMEOUT stage=%s",name);
        return false;
    }
    return true;
}
static bool phase(enum Phase state,const char *step) {
    ui->state=state;
    ui->stage=step;
    ui->percent=0;
    render(ui);
    log_event("PHASE %s reads=%u writes=%u blocks=%u",step,reads,writes,blocks);
    return !stop();
}
static bool timed_out(uint64_t start, unsigned ms) {
    return now_us()-start>=(uint64_t)ms*1000;
}
static bool readreg(unsigned addr,uint32_t *val) {
    uint32_t raw;
    if (!verified || !io(0xc1,0,addr,0xffff,&raw)) return false;
    reads++;
    *val=__builtin_bswap32(raw);
    return true;
}
static bool writeport(unsigned port,unsigned addr,unsigned value) {
    if (!verified || value>65535 || !io(0xc5,port,addr,value,NULL)) return false;
    writes++;
    return true;
}
static bool wr(unsigned addr,unsigned value) {return writeport(0,addr,value);}
static bool wait_for(unsigned addr,uint32_t mask,unsigned lo,unsigned hi,unsigned ms) {
    uint64_t begin=now_us();
    uint32_t n=0;
    unsigned tries=0;
    do {
        if(!readreg(addr,&n)) return false;
        if(n!=UINT32_MAX && (n&mask)>=lo && (n&mask)<=hi) return true;
        if ((++tries & 31u)==0 && stop()) return false;
        if ((tries&255u)==0 && now_us()==begin) {
            clock_fault=true;
            log_event("CLOCK_STOP stage=%s polls=%u",ui->stage,tries);
            return false;
        }
        if (tries>=100000) break;
    } while(!timed_out(begin,ms));
    log_event("WAIT_FAIL reg=%06X mask=%08lX got=%08lX min=%u max=%u tries=%u",
        addr,(unsigned long)mask,(unsigned long)n,lo,hi,tries);
    return false;
}
/* The same two status bits mean different things before/after the
 * runtime upload. Sample in RAM. No SD I/O inside the polling loop. */
static bool wait_ready(unsigned expected) {
    const uint64_t start=now_us();
    uint64_t checkpoint=start;
    uint32_t first=0, last=0, counts[4]={0};
    unsigned polls=0, invalid=0, changes=0;
    const char *result="LIMIT";
    bool ready=false;
    while (polls<100000) {
        uint32_t raw;
        if (!readreg(0x20e,&raw)) { result="IO"; break; }
        if (!polls) first=raw;
        else if ((raw&12u)!=(last&12u) || (raw==UINT32_MAX)!=(last==UINT32_MAX)) ++changes;
        last=raw;
        ++polls;
        if (raw==UINT32_MAX) ++invalid;
        else {
            unsigned state=raw&12u;
            ++counts[state>>2];
            if (state==expected) { result="OK"; ready=true; break; }
            if (state==8) { result="ERROR_STATE"; break; }
        }
        if ((polls&31u)==0 && stop()) { result="STOP"; break; }
        const uint64_t t=now_us();
        if ((polls&255u)==0) {
            if (t<=checkpoint) { clock_fault=true; result="CLOCK_STOP"; break; }
            checkpoint=t;
        }
        if (t-start>=1000000u) { result="TIMEOUT"; break; }
    }
    log_event("READY_TRACE stage=%s reg=00020E mask=0C expect=%02X result=%s polls=%u "
              "first=%08lX last=%08lX changes=%u n00=%lu n04=%lu n08=%lu n0C=%lu "
              "invalid=%u elapsed_us=%u",ui->stage,expected,result,polls,(unsigned long)first,
              (unsigned long)last,changes,(unsigned long)counts[0],(unsigned long)counts[1],
              (unsigned long)counts[2],(unsigned long)counts[3],invalid,(unsigned)(now_us()-start));
    return ready && log_ok();
}
static bool check_images(void) {
    if(!phase(LOAD,"IDENTIFY")) return false;
    uint64_t begin=now_us();
    for (unsigned n=0;n<sizeof(images);n+=512) {
        if(!io(0xb7,0,0xae400+n,0,images+n/4)) {
            log_event("ROM_READ_FAIL offset=%06X",0xae400+n);
            return false;
        }
        if (!n) {
            uint32_t sum=crc32((const uint8_t*)images,512);
            log_event("IDENTIFY block_crc=%08lX expected=7BF31B91",(unsigned long)sum);
            if (sum!=0x7bf31b91u) return false;
        }
        if (!(n&0xffff)) {
            ui->percent=n*100/sizeof(images);
            render(ui);
            if (stop() || timed_out(begin,10000)) return false;
        }
    }
    uint32_t a=crc32((const uint8_t*)images+0xcc,0xb09f8);
    uint32_t b=crc32((const uint8_t*)images+0xb0ac4,0x644);
    log_event("TUNER_DATA main_crc=%08lX loader_crc=%08lX",
        (unsigned long)a,(unsigned long)b);
    return log_ok() && a==0x0519a5b5u && b==0x264922acu;
}
/* Handshake between the receiver and its volatile boot loader. */
static bool serial_ready(void) {
    return wait_for(0x60000,127,1,127,250);
}
static bool start_packet(const uint8_t *bytes,unsigned count) {
    if (!wr(0x60002,0x80) || !serial_ready() ||
        !wait_for(0x60006,255,6,6,300)) return false;
    if(!pause_us(110))return false;
    for (unsigned i=0;i<count;i++) if(!wr(0x60006,bytes[i])) return false;
    if(!serial_ready()) return false;
    if(!pause_us(110))return false;
    if(!wait_for(0x60006,255,6,6,300)) return false;
    return pause_us(110);
}
static bool power_up(void) {
    static const uint16_t seq[][2]={
        {0,1},{0,0},{0x240,0xffff},{0x242,0xffff},{0x248,0},{0x24a,0},
        {0x254,0x40},{0x226,0},{0x200,0},{0x202,0xca},{0x204,0xca},
        {0x206,0},{0x208,0x100},{0x20a,0x100}
    };
    if(!phase(START,"CONTROL")) return false;
    uint32_t status, audio, video;
    if(!readreg(0x20e,&status) || !readreg(2,&audio) || !readreg(4,&video)) return false;
    log_event("BEFORE_CONTROL state=%08lX audio=%08lX video=%08lX",
        (unsigned long)status,(unsigned long)audio,(unsigned long)video);
    if (!log_ok() || (status==UINT32_MAX && audio==UINT32_MAX && video==UINT32_MAX)) return false;
    control_start=now_us();
    if(!step("01 RESET",5))return false;
    for(unsigned k=0;k<sizeof(seq)/sizeof(seq[0]);k++)
        if(!wr(seq[k][0],seq[k][1]))return false;
    if(!step("02 CONFIG",15))return false;
    if(!wr(0x60100,1) || !wr(0x6000a,12) || !wr(0x60002,12) ||
       !wr(0x60100,0))return false;
    static const uint8_t first[]={0xae,0,0,0,0},second[]={0xae,0x44,0,0xff,0xff};
    if(!step("03 SYNC",25) || !start_packet(first,sizeof(first))) return false;
    if(!step("04 LOADER",40))return false;
    const uint8_t *loader=(const uint8_t*)images+0xb0ac4;
    for(unsigned i=0;i<0x644;i++) {
        if(!wr(0x60006,loader[i]))return false;
        if((i&3u)==3 && !pause_us(1))return false;
        if((i&63u)==63 && stop())return false;
    }
    if(!step("05 ACK",65))return false;
    if(!wait_for(0x60006,255,6,6,300))return false;
    if(!pause_us(110))return false;
    if(!wait_for(0x60002,UINT32_MAX,0,0,300))return false;
    if(!pause_us(1))return false;
    if(!step("06 SYNC",75) || !start_packet(second,sizeof(second)))return false;
    if(!pause_us(110))return false;
    if(!step("07 START",85))return false;
    if(!wr(0x60006,8) || !wr(0x60006,0) || !wr(0x60006,0xff) ||
       !wr(0x60006,0xff)) return false;
    if(!step("08 READY",95))return false;
    return wait_ready(4);
}
static bool send_runtime(void) {
    if(!phase(UPLOAD,"RUNTIME")) return false;
    const uint8_t *blob=(const uint8_t*)images+0xcc;
    uint64_t begin=now_us();
    for(unsigned n=0;n<0xb09f8;n++) {
        if(n==76 || (n>=128 && !(n&63))) {
            if(!wait_for(0x60026,255,0,n==76?75:64,100)) {
                log_event("FIFO_FAIL byte=%u",n); return false;
            }
        }
        if(!wr(0x600f0,blob[n])) {log_event("SEND_FAIL byte=%u",n);return false;}
        if((n&4095)==4095) {
            if(stop() || timed_out(begin,35000)) return false;
            unsigned pc=(n+1)*100/0xb09f8;
            if(pc/10!=ui->percent/10) { ui->percent=pc; render(ui); }
        }
    }
    if (!wait_for(0x60026,255,0,0,250) || !wait_ready(12)) return false;
    if(!wr(0,2) || !wait_for(4,256,256,256,1500)) return false;
    log_event("RUNTIME_READY bytes=%u elapsed_ms=%u",0xb09f8,(unsigned)((now_us()-begin)/1000));
    return !stop();
}
/* This probe only uses the fixed requests from the UNSJ01 rev.0 receiver
 * interface. 1102 is the initial tune. 1201 is an asynchronous channel change.
 * 1509 reads a single status byte plus padding using the normal port. */
static bool packet(unsigned tag,unsigned arg,uint32_t *resp,uint32_t *data) {
    unsigned length;
    switch (tag) {
        case 0x1102: case 0x1201:
            if ((arg&255) || arg<(13u<<8) || arg>(62u<<8))return false;
            length=5;break;

        case 0x1401: if(arg!=0x0800)return false; length=5;break;
        case 0x1402: if(arg!=0x6400)return false; length=6;break;
        case 0x1308: if(arg!=0)return false; length=7;break;
        case 0x1509:
            if(arg!=0x3201 && arg!=0x3601 && arg!=0x2101)return false;
            length=6;break;
        default:return false;
    }
    if(stop() || !wait_for(0x60008,UINT32_MAX,0,0,300) || !pause_us(100)) return false;
    if(!writeport(3,0x6000e,tag) || !writeport(3,0x6000e,length) ||
       !writeport(3,0x6000e,arg))return false;
    if(length==7 && !writeport(3,0x6000e,0))return false;
    if(tag==0x1201) {
        /* Give the channel switch time to complete. Never spin on an
         * empty reply queue or continue sending commands after a timeout. */
        if(!pause_us(180000))return false;
        unsigned i;
        for(i=0;i<200;i++) {
            uint32_t queued;
            if(stop() || !readreg(0x60008,&queued) || queued>4096)return false;
            if(queued>=8)break;
            if(!pause_us(15000))return false;
        }
        if(i==200){log_event("SWITCH_TIMEOUT ch=%u",arg>>8);return false;}
    } else if(!wait_for(0x60008,UINT32_MAX,8,4096,600))return false;
    if(!io(0xc1,3,0x6000e,0xffff,resp))return false;
    reads++;
    if(tag!=0x1509) {
        if(!io(0xc1,3,0x6000e,0xffff,data))return false;
        reads++;
        return *resp!=UINT32_MAX && *data!=UINT32_MAX;
    }
    uint32_t pad;
    return readreg(0x6000e,data) && readreg(0x6000e,&pad) &&
           readreg(0x6000e,&pad) && readreg(0x6000e,&pad) &&
           *resp!=UINT32_MAX && *data!=UINT32_MAX;
}
/* Do not use packet() here. A variable-length reply must be
 * consumed incrementally without a blocking wait in the live loop. */
bool cc_count(uint32_t *n) {return readreg(0x60008,n);}
bool guide_query(unsigned mask) {
    if(!verified || (mask!=64 && mask!=4 && mask!=32))return false;
    return delay_us(100) && writeport(3,0x6000e,0x1405) && writeport(3,0x6000e,6) &&
           writeport(3,0x6000e,mask<<8);
}
bool guide_filter(bool collect) {
    if(!verified)return false;
    return delay_us(100) && writeport(3,0x6000e,0x1402) && writeport(3,0x6000e,6) &&
           writeport(3,0x6000e,collect?0x6400:0x2000);
}
bool cc_request(void) {
    return delay_us(100) && writeport(3,0x6000e,0x1406) && writeport(3,0x6000e,5) &&
           writeport(3,0x6000e,0x0800);
}
bool cc_read(uint32_t *v,bool packed) {
    if(!packed)return readreg(0x6000e,v);
    if(!verified || !io(0xc1,3,0x6000e,0xffff,v))return false;
    ++reads;
    return true;
}
static bool receiver_byte(unsigned reg,unsigned *out) {
    uint32_t head,answer;
    if (!packet(0x1509,reg*256u+1u,&head,&answer)) {
        if(!stop())log_event("BYTE_FAIL ch=%u reg=%02X",ui->channel,reg);
        return false;
    }
    *out=answer&255u;
    return true;
}
static bool status_byte(unsigned *out) { return receiver_byte(0x32,out); }

/* Preserve the distinction between a transport failure, a clean negative
 * response and the radio never reaching the expected state. */
static bool request(unsigned tag,unsigned arg,bool *accepted) {
    uint32_t head=0,ack=0;
    uint64_t begin=now_us();
    *accepted=false;
    if(!packet(tag,arg,&head,&ack)){
        if(!stop())log_event("REQUEST_FAIL stage=%s ch=%u tag=%04X",ui->stage,ui->channel,tag);
        return false;
    }
    unsigned byte=ack&255u;
    *accepted=tag==0x1102?byte==255 : tag==0x1401?byte==8 :
              tag==0x1402?byte==(100u|5u) : byte!=0;
    log_event("COMMAND stage=%s ch=%u tag=%04X arg=%04X response=%08lX ack=%08lX accepted=%u elapsed_ms=%u",
              ui->stage,ui->channel,tag,arg,(unsigned long)head,(unsigned long)ack,
              (unsigned)*accepted,(unsigned)((now_us()-begin)/1000));
    return log_ok();
}
static bool select_channel(unsigned ch,bool change,unsigned limit,bool *locked,bool *replied) {
    bool ack=false;
    *locked=false;
    if(ch<13 || ch>62 || !request(change?0x1201:0x1102,ch<<8,&ack))return false;
    *replied=ack;
    if(!ack) {
        log_event("CHANNEL physical=%u response=REJECTED",ch);
        return log_ok();
    }
    unsigned state=0,peak=0,seen=0,polls=0;
    uint64_t begin=now_us();
    for(unsigned j=0;j<limit;j++) {
        if(!pause_us(150000) || stop() || !status_byte(&state))return false;
        ++polls;
        if(state>peak)peak=state;
        seen=state==10?seen+1:0;
        if(seen==2)break;
    }
    *locked=seen==2;
    log_event("CHANNEL physical=%u mode=%s last32=%u peak32=%u consecutive10=%u polls=%u elapsed_ms=%u",
              ch,change?"SWITCH":"START",state,peak,seen,polls,(unsigned)((now_us()-begin)/1000));
    return log_ok();
}
static bool follow_up(bool extra) {
    bool a=false,b=false,c=false;
    if(!request(0x1401,0x0800,&a))return false;
    if(a && !request(0x1402,0x6400,&b))return false;
    if(extra && a && b && !request(0x1308,0,&c))return false;
    log_event("FOLLOW_UP ch=%u ok1401=%u ok1402=%u attempted1308=%u ok1308=%u",
              ui->channel,(unsigned)a,(unsigned)b,(unsigned)(extra&&a&&b),(unsigned)c);
    return log_ok();
}

static uint32_t tmp[128],lead[10*128];
static uint32_t frame[0x18000/4] __attribute__((aligned(32)));
static uint32_t sound[1600];
static unsigned payload;
static bool transfer(unsigned addr,unsigned len,uint32_t *p) {
    if(!verified || !io(0xc3,0,addr,(uint16_t)len,p)){failed_addr=addr;return false;}
    ++blocks;payload+=len;return true;
}
static bool audio_side(unsigned addr,unsigned len,uint32_t *dest) {
    while(len>=512) {
        if(!transfer(addr,512,dest)) return false;
        len-=512;addr+=512;dest+=128;
    }
    if(len) {
        /* Do not let unused padding spill into the second side or its statistics. */
        if(!transfer(addr,len,tmp)) return false;
        memcpy(dest,tmp,len);
    }
    return true;
}
static bool get_audio(uint32_t *flags,unsigned bytes) {
    if (bytes!=512 && bytes!=800 && bytes!=3200) return false;
    if (!readreg(2,flags) || *flags==UINT32_MAX)return false;
    return audio_side(0x40000,bytes,sound) && audio_side(0x41000,bytes,sound+bytes/4) &&
        wr(2,0x80);
}
static bool get_video(uint32_t *flags, bool split,bool playing) {
    if(!readreg(4,flags) || !wr(4,0x80))return false;
    // Retain all ten prefix sectors for statistics only. In the second pass,
    // restart the address after the 512-byte header, as in the fallback read.
    for (unsigned i=0;i<10;i++) {
        unsigned pos=(split && i)?i-1:i;
        if(!transfer(0x80000+pos*512,512,lead+i*128))return false;
    }
    if(playing && !stream_service())return false;
    for (unsigned k=0;k<6;k++) {
        for (unsigned j=0;j<32;j++) {
            if(!transfer(0x80000+j*512,512,frame+(k*32+j)*128)) return false;
            if(playing && (j&7)==7 && !stream_service())return false;
        }
        if (!playing && stop()) return false;
    }
    return true;
}
bool stream_video(uint32_t **picture,uint32_t *flags,bool sequential) {
    /* In compatibility mode preserve the complete contiguous C3 transfer
     * used by the successful 1.4 still capture. */
    if(!get_video(flags,true,!sequential))return false;
    cc_video(lead);
    *picture=frame;
    return true;
}
bool stream_audio(uint32_t *left,uint32_t *right,uint32_t *flags) {
    if(!get_audio(flags,3200))return false;
    memcpy(left,sound,3200);
    memcpy(right,sound+800,3200);
    return true;
}
bool stream_reception(unsigned *status) { return status_byte(status); }
bool stream_interrupted(void) {return interrupted;}

static unsigned sample_word(const uint32_t *buf,unsigned n) {
    return (buf[n/2]>>(16*(n&1))) & 65535u;
}
static unsigned diversity(const uint32_t *buf,unsigned count,unsigned *constant) {
    unsigned changes=0,blank=0;
    for(unsigned i=0;i<count;i++) {
        if(!buf[i] || buf[i]==UINT32_MAX) ++blank;
        if(i && buf[i]!=buf[i-1]) ++changes;
    }
    *constant=blank;
    return changes;
}
/* Keep short reads comparable with v1.2, then use a separate synchronized
 * pass. Do not compare checksums across the change in format. */
typedef struct {
    uint32_t crc, flags;
    unsigned blank, changes, span, zeroWords, active, singles, both, tail;
    uint32_t last;
    bool usable,allZero;
} AudioStat;
static bool audio_window(unsigned per_side,unsigned repeats,AudioStat *best) {
    unsigned active=0,singles=0,both=0,tail=0;
    uint32_t last=0;
    bool allZero=true;
    *best=(AudioStat){0};
    for(unsigned i=0;i<repeats;i++) {
        if(stop())return false;
        uint64_t t=now_us();
        AudioStat a={0};
        if(!get_audio(&a.flags,per_side))return false;
        last=a.flags;
        unsigned low=last&3;
        singles+=low==1 || low==2;
        both+=low==3;
        tail=low==3?tail+1:0;
        a.changes=diversity(sound,per_side/2,&a.blank);
        unsigned lo=65535,hi=0;
        for(unsigned j=0;j<per_side;j++) {
            unsigned v=sample_word(sound,j)^32768;
            if(v<lo)lo=v;
            if(v>hi)hi=v;
            if(!(j&1) && !sound[j/2])++a.zeroWords;
        }
        a.span=hi-lo;
        if(a.zeroWords!=per_side/2)allZero=false;
        a.usable=a.changes>=per_side/32 && a.blank<per_side*15/32 &&
                 a.span>=12 && a.flags!=UINT32_MAX;
        if(a.usable)++active;
        if(!i || (a.usable && !best->usable) || (best->usable==a.usable && a.span>best->span)) {
            a.crc=crc32((uint8_t*)sound,2*per_side);
            *best=a;
        }
        if(repeats>1) {
            uint64_t elapsed=now_us()-t;
            if(elapsed<33600 && !pause_us(33600-(unsigned)elapsed))return false;
        }
    }
    best->active=active;
    best->singles=singles;
    best->both=both;
    best->tail=tail;
    best->last=last;
    best->allZero=allZero;
    return true;
}
static bool prime_audio(void) {
    uint32_t a=0,b=0;
    if(!wr(2,0x80) || !pause_us(10) || !wr(2,0x80) ||
       !readreg(2,&a) || !readreg(0x258,&b))return false;
    if(a==UINT32_MAX || b==UINT32_MAX) {
        log_event("AUDIO_SYNC invalid flags=%08lX ref=%08lX",(unsigned long)a,(unsigned long)b);
        return false;
    }
    bool extra=((a>>3)&1)==((b>>11)&1);
    if(extra && !wr(2,0x80))return false;
    if(!wait_for(2,4,4,4,500))return false;
    AudioStat warm;
    if(!audio_window(800,20,&warm))return false;
    log_event("AUDIO_SYNC flags=%08lX ref=%08lX extra=%u warm=20 per_side=800 active=%u span=%u",
              (unsigned long)a,(unsigned long)b,(unsigned)extra,warm.active,warm.span);
    return log_ok();
}
typedef struct {
    unsigned ch, n, vc, ac, rank, paired;
    const char *name;
    enum Phase status;
} Candidate;
static Candidate best;
static uint16_t preview[256*192],pass_preview[256*192];
static unsigned preview_rank,total_samples,black_count,zero_count,passes;
const uint16_t *preview_pixels(void) {return preview;}

/* Nothing from a TV program is written to disk. Keep one diagnostic still
 * from the highest scoring video pass in RAM while the app remains open. */
static void remember_frame(void) {
    for(unsigned i=0;i<256*192;++i)
        pass_preview[i]=(uint16_t)(sample_word(frame,i)|0x8000u);
}
static void panel(enum Phase state,const char *name,unsigned pct) {
    ui->state=state;
    ui->stage=name;
    ui->percent=pct;
    render(ui);
}
static bool measure(const char *mode,unsigned rounds,bool full) {
    ui->videos=ui->audios=ui->rounds=0;
    ui->goal=rounds;
    panel(CAPTURE,mode,0);
    log_event("AV_PASS ch=%u mode=%s rounds=%u per_side=%u",ui->channel,mode,rounds,full?3200:512);
    if(stop())return false;
    uint32_t prevV=0,prevA=0;
    unsigned vscore=0,ascore=0,black=0,silent=0,locked=0,streak=0,firstV=0,firstA=0,paired=0;
    bool haveV=false,haveA=false;
    unsigned lastPair=0,lastV=0,lastA=0,detail=0;
    uint64_t start=now_us();
    for(unsigned n=0;n<rounds;n++) {
        if(stop())return false;
        uint32_t vf=0;
        unsigned status,side=full?3200:512,repeats=full?8:1;
        if(!status_byte(&status))return false;
        locked+=status==10;
        streak=status==10?streak+1:0;
        if(!streak)haveV=haveA=false;
        AudioStat a;
        if(!audio_window(side,repeats,&a)) {log_event("AUDIO_FAIL sample=%u",n+1);return false;}
        bool audioOk=status==10 && a.usable && (!full || a.active>=2);
        if(audioOk) {
            if(!firstA)firstA=n+1;
            lastA=n+1;
            if(haveA && prevA!=a.crc) ++ascore;
            prevA=a.crc;haveA=true;
        }
        silent+=a.allZero;
        if(!get_video(&vf,full,false)) {log_event("VIDEO_FAIL sample=%u",n+1);return false;}
        unsigned vb=0,vc=diversity(frame,sizeof(frame)/4,&vb);
        uint32_t v=crc32((uint8_t*)frame,sizeof(frame));
        uint32_t prefix=crc32((uint8_t*)lead,sizeof(lead));
        unsigned high=0,smooth=0,dark=0,interior=0;
        for(unsigned j=0;j<sizeof(frame)/2;j++) {
            unsigned x=sample_word(frame,j);
            dark+=(x&32767u)==0;
            if(!j) continue;
            unsigned y=sample_word(frame,j-1);
            high+=x>>15;
            unsigned delta=0;
            for(unsigned k=0;k<15;k+=5) {
                unsigned c=(x>>k)&31,b=(y>>k)&31;
                delta+=c>b?c-b:b-c;
            }
            if(delta<12) ++smooth;
            if(j>=4096 && j<45056 && (x&32767u)!=(y&32767u))++interior;
        }
        if(dark==49152)++black;
        bool videoOk=status==10 && vc>=128 && vb<24000 && smooth>=16384 &&
                     interior>=128 && vf!=UINT32_MAX;
        if(videoOk) {
            if(!firstV)firstV=n+1;
            lastV=n+1;
            if(haveV && prevV!=v) ++vscore;
            prevV=v;haveV=true;
            if(audioOk){++paired;lastPair=n+1;}
            if(interior>detail){remember_frame();detail=interior;}
        }
        ++total_samples;
        black_count+=dark==49152;
        zero_count+=a.allZero;
        ui->rounds=n+1;
        ui->videos=vscore;
        ui->audios=ascore;
        ui->percent=(n+1)*100/rounds;
        log_event("SAMPLE ch=%u mode=%s n=%u state32=%u af=%08lX afill=%u/%u acrc=%08lX span=%u zero=%u audio=%u "
                  "vf=%08lX vcrc=%08lX prefix=%08lX high=%u dark=%u inner=%u smooth=%u video=%u ms=%u",
                  ui->channel,mode,n+1,status,(unsigned long)a.flags,a.active,repeats,(unsigned long)a.crc,
                  a.span,(unsigned)a.allZero,(unsigned)audioOk,(unsigned long)vf,(unsigned long)v,
                  (unsigned long)prefix,high,dark,interior,smooth,(unsigned)videoOk,(unsigned)((now_us()-start)/1000));
        if(stop())return false;
        render(ui);
        if(!full && !pause_us(155000))return false;
    }
    bool stable=locked*2>=rounds && streak>=3;
    bool video=stable && vscore>=2 && lastV+2>=rounds;
    bool audio=stable && ascore>=2 && lastA+2>=rounds;
    bool both=video && audio && paired>=3 && lastPair+2>=rounds;
    bool confirm=both && rounds>4;
    enum Phase outcome=confirm?DONE:(video&&audio)?PART:video?VIDEO_ONLY:audio?AUDIO_ONLY:
        (black==rounds && silent==rounds && stable)?BLACK_SILENT:PART;
    unsigned rank=(confirm?10000u:video?5000u:audio?4000u:0u)+(firstV?400u:0u)+(firstA?300u:0u)
                 +vscore*10+ascore*10+locked;
    if(!passes || rank>best.rank)
        best=(Candidate){ui->channel,rounds,vscore,ascore,rank,paired,mode,outcome};
    if(detail && (!ui->previewCh || rank>preview_rank)) {
        memcpy(preview,pass_preview,sizeof(preview));
        preview_rank=rank;
        ui->previewCh=ui->channel;
    }
    ++passes;
    log_event("AV_SUMMARY ch=%u mode=%s result=%s state10=%u/%u black_frames=%u zero_windows=%u "
              "first_video=%u first_audio=%u final_streak=%u video_changes=%u audio_changes=%u paired=%u elapsed_ms=%u",
              ui->channel,mode,names[outcome],locked,rounds,black,silent,firstV,firstA,streak,vscore,ascore,paired,
              (unsigned)((now_us()-start)/1000));
    if(!log_ok())return false;
    if(both && rounds==4) {
        log_event("CONFIRM ch=%u reason=SHORT_PAIR",ui->channel);
        if(!pause_us(400000))return false;
        return measure("RECHECK",12,false);
    }
    return true;
}
static bool sample_receipt(void) {
    unsigned a=0,b=0;
    if(!receiver_byte(0x36,&a) || !receiver_byte(0x21,&b))return false;
    log_event("RX_OBS ch=%u stage=%s reg36=%02X reg21=%02X",ui->channel,ui->stage,a,b);
    return log_ok();
}
/* First collect independent baseline results. A later failure in an
 * optional post-tune command cannot erase the scan already written to SD. */
static enum Phase survey(void) {
    unsigned hits[MAX_HITS]={0}, tuned=0;
    unsigned replies=0;
    const unsigned end=40;
    if(!phase(TUNE,"SCAN"))return PROBLEM;
    for(unsigned i=0;i<end && ui->found<MAX_HITS;i++) {
        if(stop())return CANCEL;
        unsigned ch=i==0?16:i<=3?12+i:13+i;
        ui->channel=ch;
        ui->goal=ui->rounds=ui->videos=ui->audios=0;
        panel(TUNE,"SCAN",100*i/end);
        bool locked,accepted;
        if(!select_channel(ch,false,21,&locked,&accepted))return PROBLEM;
        replies+=accepted;
        tuned=ch;
        ++ui->scanned;
        if(!locked)continue;
        hits[ui->found++]=ch;
        if(!pause_us(400000) || !measure("BASE",4,false))return PROBLEM;
        if(best.status==DONE)break;
    }
    log_event("SCAN_SUMMARY scanned=%u hits=%u channels=%u,%u,%u,%u,%u",
              ui->scanned,ui->found,hits[0],hits[1],hits[2],hits[3],hits[4]);
    if(stop())return CANCEL;
    if(!ui->found)return replies?NO_LOCK:PROBLEM;

    /* Reproduce the startup path on the first signal. Test actual channel
     * changes on other hits next, returning to the first one last. */
    for(unsigned i=0;i<=ui->found && best.status!=DONE;i++) {
        bool change=i!=0;
        unsigned ch=hits[i%ui->found];
        if(stop())return CANCEL;
        ui->channel=ch;
        ui->goal=ui->rounds=ui->videos=ui->audios=0;
        panel(TUNE,change?"SWITCH":"START",100*i/(ui->found+1));
        if(change || tuned!=ch) {
            bool locked,accepted;
            if(!select_channel(ch,change,40,&locked,&accepted))return PROBLEM;
            tuned=ch;
            if(!locked)continue;
        }
        if(!sample_receipt())return PROBLEM;
        panel(CAPTURE,"AUDIO SYNC",0);
        if(!prime_audio()) {log_event("AUDIO_SYNC_FAIL ch=%u",ch);return PROBLEM;}
        if(!change && !pause_us(350000))return PROBLEM;
        panel(CAPTURE,"POST TUNE",0);
        if(!follow_up(change))return PROBLEM;
        if(!measure(change?"SWITCH AV":"START AV",change?16:12,true))return PROBLEM;
    }
    ui->channel=best.ch;
    ui->rounds=ui->goal=best.n;
    ui->videos=best.vc;
    ui->audios=best.ac;
    ui->percent=100;
    ui->stage=best.name;
    if(best.status==BLACK_SILENT && (zero_count!=total_samples || black_count!=total_samples))
        return PART;
    return best.status;
}
/* Manual changes follow the same 8 full stereo blocks / 1 frame
 * cadence as the working AUTO probe. A quiet program or a receiver
 * that never reports a single ready page must still reach live mode. */
static bool quickEntry;
/* One shot, never persisted. Only a completed area sweep or clean
 * viewing session can hand off an idle port to the next direct tune. */
static bool warmReady,warmTrial;
static bool preroll(void) {
    enum { GROUPS=10, READS=8 };
    uint64_t begin=now_us();
    unsigned n=0,active=0,stable=0,single=0,both=0;
    uint32_t last=0;
    unsigned preTail=0;
    ui->rounds=0;
    ui->goal=GROUPS;
    panel(CAPTURE,"AUDIO LOCK",90);
    while(n<GROUPS) {
        unsigned status;
        uint32_t vf;
        AudioStat a;
        if(stop() || !status_byte(&status) || !audio_window(3200,READS,&a) ||
           !get_video(&vf,true,false) || vf==UINT32_MAX)return false;
        ++n;
        last=a.last;
        preTail=a.tail==READS?preTail+READS:a.tail;
        active+=a.active;
        single+=a.singles;
        both+=a.both;
        bool signal=status==10 && a.active>=2;
        stable=signal?stable+1:0;
        ui->rounds=n;
        ui->percent=90+n;
        /* Leave time for data to arrive, but never require loud audio.
         * A persistent 11 state gets one last alignment below. */
        if((signal && a.singles>=4) || stable>=2 || n==GROUPS ||
           (quickEntry && n>=2 && status==10 && a.singles>=3))break;
        render(ui);
    }
    log_event("PREROLL ch=%u groups=%u reads=%u active=%u single=%u low3=%u tail=%u last=%08lX ms=%u",
              ui->channel,n,n*READS,active,single,both,preTail,(unsigned long)last,
              (unsigned)((now_us()-begin)/1000));
    ui->rounds=ui->goal=0;
    return !stop();
}
/* Finish the panel update, sound setup and ring clear BEFORE this
 * point. No rendering, file access or long waits after final sync. */
bool stream_align(bool switched,uint64_t *stamp) {
    uint32_t before,after;
    if(stop() || !readreg(2,&before) || before==UINT32_MAX)return false;
    /* After the final probe frame and panel update the input may
     * already be a block behind, even after a healthy group. */
    bool retry=switched && (before&3)==3;
    after=before;
    if(retry && (!prime_audio() || !readreg(2,&after) || after==UINT32_MAX))return false;
    *stamp=stream_ticks();
    log_event("HANDOFF ch=%u route=%s before=%08lX align=%u after=%08lX",
              ui->channel,switched?"TUNE":"AUTO",(unsigned long)before,
              (unsigned)retry,(unsigned long)after);
    return !stop();
}
/* Non-blocking observation immediately after an ordinary stereo ACK. */
bool stream_flags(uint32_t *f) { return readreg(2,f) && *f!=UINT32_MAX; }
bool stream_pending(uint32_t *after,uint32_t *ref) {
    return readreg(2,after) && *after!=UINT32_MAX &&
           readreg(0x258,ref) && *ref!=UINT32_MAX;
}
static enum Phase tune_live(unsigned ch) {
    bool locked=false,accepted=false;
    ui->channel=ch;
    ui->rounds=ui->goal=ui->videos=ui->audios=0;
    panel(TUNE,"SWITCH",15);
    if(!select_channel(ch,true,33,&locked,&accepted))return PROBLEM;
    ++ui->scanned;
    bool via_switch=locked;
    if(!locked) {
        if(stop())return CANCEL;
        panel(TUNE,"RETRY",38);
        if(!select_channel(ch,false,32,&locked,&accepted))return PROBLEM;
        if(!locked)return accepted?NO_LOCK:PROBLEM;
    }
    ++ui->found;
    if(!sample_receipt())return PROBLEM;
    hold_log();
    if(!log_ok())return SDFAIL;
    panel(CAPTURE,"AUDIO SYNC",62);
    if(!prime_audio() || (!via_switch && !pause_us(350000)))return PROBLEM;
    panel(CAPTURE,"POST TUNE",87);
    if(!follow_up(via_switch))return PROBLEM;
    if(!preroll())return PROBLEM;
    return DONE;
}
/* Called only after PCM has stopped and the shared port is drained.
 * tune_live also attempts START on a rejected/unlocked fast switch. */
enum Phase stream_reselect(unsigned channel){
    if(stop())return CANCEL;
    if(!buffering || !log_ok() || failed_addr || !cc_idle() || guide_fault())return PROBLEM;
    return tune_live(channel);
}
/* Cold selection uses the requested station from the first START.
 * The former sweep of an unrelated station remains available via R.
 * The initial tune, warm stereo reads and FIFO checks are shared with
 * the working receiver path. Only short-circuit repeated measurements. */
static enum Phase quick_tune(unsigned ch){
    bool locked=false,ack=false;
    ui->channel=ch;
    log_event("ROUTE QUICK target=%u",ch);
    if(!phase(TUNE,"TUNE"))return PROBLEM;
    hold_log();
    if(!select_channel(ch,false,24,&locked,&ack))return PROBLEM;
    ++ui->scanned;
    if(!locked){
        if(stop())return CANCEL;
        log_event("QUICK_RETRY ch=%u ack=%u",ch,ack);
        return tune_live(ch);
    }
    ++ui->found;
    if(!sample_receipt())return PROBLEM;
    panel(CAPTURE,"SYNC",75);
    if(!prime_audio() || !pause_us(350000) || !follow_up(false))return PROBLEM;
    if(!preroll())return PROBLEM;
    log_event("QUICK_READY ch=%u elapsed_ms=%u",ch,(unsigned)((now_us()-epoch)/1000));
    return DONE;
}
static enum Phase begin_live(unsigned requested) {
    unsigned target=requested;
    bool switched=requested!=0;
    if(!requested) {
        log_event("ROUTE AUTO using v1.4 scan order");
        enum Phase outcome=survey();
        if(outcome!=DONE) {
            if(outcome!=AUDIO_ONLY && outcome!=VIDEO_ONLY && outcome!=PART &&
               outcome!=BLACK_SILENT)return outcome;
            target=best.ch;
            if(!target)return NO_LOCK;
            log_event("AUTO_FALLBACK ch=%u reason=%s",target,names[outcome]);
            switched=true;
            enum Phase fallback=tune_live(target);
            if(fallback!=DONE)return fallback;
        }
        target=ui->channel;
    } else if(warmTrial) {
        enum Phase status=tune_live(target);
        if(status!=DONE)return status;
        log_event("WARM_READY ch=%u elapsed_ms=%u",target,(unsigned)((now_us()-epoch)/1000));
    } else if(quickEntry) {
        enum Phase status=quick_tune(target);
        if(status!=DONE)return status;
    } else {
        unsigned seed=target==16?21:16;
        log_event("ROUTE DIRECT seed=%u target=%u",seed,target);
        ui->channel=seed;
        if(!phase(TUNE,"PRE TUNE"))return PROBLEM;
        bool locked=false,accepted=false;
        if(!select_channel(seed,false,15,&locked,&accepted))return PROBLEM;
        ++ui->scanned;
        if(locked) {
            ++ui->found;
            if(!sample_receipt())return PROBLEM;
            panel(CAPTURE,"AUDIO SYNC",25);
            if(!prime_audio() || !pause_us(350000))return PROBLEM;
            panel(CAPTURE,"POST TUNE",60);
            if(!follow_up(false) || !measure("START AV",12,true))return PROBLEM;
        } else log_event("SEED_SKIP ch=%u accepted=%u",seed,(unsigned)accepted);
        if(stop())return CANCEL;
        enum Phase outcome=tune_live(target);
        if(outcome!=DONE)return outcome;
    }
    for(;;) {
        if(stop())return CANCEL;
        unsigned previous=target;
        ui->channel=target;
        ui->previewCh=0;
        hold_log();
        if(!log_ok())return SDFAIL;
        panel(CAPTURE,"PLAY",100);
        log_event("PLAY_READY ch=%u route=%s elapsed_ms=%u",target,warmTrial?"WARM":quickEntry?"QUICK":"NORMAL",(unsigned)((now_us()-epoch)/1000));
        enum PlayerExit outcome=play_channel(ui,&target,switched);
        if(outcome!=PLAY_ERROR || ui->rounds || ui->audios)warmTrial=false;
        switched=true;
        show_saving();
        flush_log();
        if(!log_ok())return SDFAIL;
        if(outcome==PLAY_TIMING)return CLOCKFAIL;
        if(outcome==PLAY_NO_LOCK)return NO_LOCK;
        if(interrupted && outcome==PLAY_ERROR)return CANCEL;
        if(outcome==PLAY_STOP || interrupted) {
            interrupted=false;
            ui->percent=100;
            return PLAYED;
        }
        if(outcome!=PLAY_CHANGE)return PROBLEM;
        remote_cursor(previous,target);ui_se(UI_CUE(10));
        enum Phase status=tune_live(target);
        if(status==NO_LOCK && target!=previous) {
            timer_aborted();
            log_event("RETURN previous=%u missing=%u",previous,target);
            remote_cursor(target,previous);ui_se(UI_CUE(9));
            target=previous;
            status=tune_live(previous);
        }
        if(status!=DONE)return status;
    }
}
/* Timing hints only. Read a bounded number of old logs before touching
 * the receiver. Never use these hints as programme data or skip tuning. */
static unsigned shortList,deepList,lateList;
static bool firstOnly;
bool area_first_only(void){return firstOnly;}
static unsigned log_number(const char *line,const char *key){
    const char *p=strstr(line,key);
    if(!p)return ~0u;
    p+=strlen(key);
    unsigned v=0;
    if(*p<'0' || *p>'9')return ~0u;
    while(*p>='0' && *p<='9'){
        if(v>999999)return ~0u;
        v=v*10+(*p++-'0');
    }
    return (*p==' ' || *p=='\r' || *p=='\n' || !*p)?v:~0u;
}
static bool prior_scan(FILE *file,const unsigned *list,unsigned count,unsigned *empty,unsigned *early,unsigned *late){
    char row[384];
    unsigned first=0,second=0,repeat=0,visited=0;
    bool begin=false,end=false;
    if(!fgets(row,sizeof(row),file) || (!strstr(row," DS-TV AV ") && !strstr(row," DSTV+ ")) || log_number(row," selected=")!=SCAN_AREA)return false;
    for(unsigned n=0;n<640 && fgets(row,sizeof(row),file);n++){
        if(!strchr(row,'\n'))return false;
        if(strstr(row," AREA_SKIPPED "))return false;
        if(strstr(row," AREA_BEGIN ")){
            if(begin || log_number(row," count=")!=count)return false;
            begin=true;
        }else if(strstr(row," AREA_CH ") || strstr(row," AREA_EARLY ")){
            if(!begin || end)return false;
            unsigned ch=log_number(row," ch="),pass=log_number(row," pass=");
            unsigned i=0;
            while(i<count && list[i]!=ch)++i;
            if(i==count || (pass!=1 && pass!=2))return false;
            if(strstr(row," AREA_EARLY ")){repeat|=1u<<i;continue;}
            if(pass==1 && i!=visited++)return false;
            if(pass==2 && visited!=count)return false;
            unsigned elapsed=log_number(row," ms="),parts=log_number(row," parts=");
            if(parts>=1 && parts<=3 && elapsed>=(pass==1?7050u:5250u))*late|=1u<<i;
            if(log_number(row," lock=")==1 && log_number(row," parts=")==0 && log_number(row," ms=")<30000){
                if(pass==1)first|=1u<<i;
                else second|=1u<<i;
            }
        }else if(strstr(row," AREA_END ")){
            if(!begin || end || visited!=count || log_number(row," count=")!=count ||
               log_number(row," cancelled=")!=0)return false;
            end=true;
        }else if(end && strstr(row," END status=AREA_FINISHED ")){
            *empty=first&second;
            *early=repeat;
            return true;
        }
    }
    return false;
}
static void read_scan_history(unsigned number){
    unsigned list[12],count=0,scans=0,both=~0u,already=~0u;
    for(unsigned k=1;k<=12;k++){
        unsigned ch=key_to_channel(k);
        if(ch>=13 && ch<=62)list[count++]=ch;
    }
    for(unsigned back=1;back<=12 && back<number && scans<2;back++){
        char path[80];
        snprintf(path,sizeof(path),LOGDIR "/AV%06u.LOG",number-back);
        FILE *f=fopen(path,"rb");
        if(!f)continue;
        setvbuf(f,sd_buffer,_IOFBF,sizeof(sd_buffer));
        unsigned empty=0,early=0,late=0;
        bool valid=prior_scan(f,list,count,&empty,&early,&late);
        if(fclose(f) || !valid)continue;
        ++scans;
        both&=empty;already&=early;lateList|=late;
    }
    /* After two short scans give the station a longer window again. */
    shortList=scans==2?both:0;
    deepList=shortList&already;
    log_event("AREA_PLAN history=%u short_mask=%03X deep_mask=%03X late_mask=%03X history_ms=%u",scans,shortList,deepList,lateList,(unsigned)((now_us()-epoch)/1000));
}

/* One tuner, one owner. Finish each variable-length FIFO reply before
 * retuning. The second pass only touches incomplete p/f pairs. */
static enum Phase collect_guide(void){
    unsigned list[12],count=0,ready=0,partial=0;
    for(unsigned k=1;k<=12;k++){
        unsigned ch=key_to_channel(k);
        if(ch>=13 && ch<=62)list[count++]=ch;
    }
    ui->state=TUNE;ui->stage="AREA";
    hold_log();
    log_event("AREA_BEGIN count=%u passes=2 max_ms=%u retry_ms=%u",count,quickEntry?12500:21000,quickEntry?9250:15500);
    firstOnly=false;
    bool released=!area_shortcut(),started=false;
    enum Phase result=DONE;
    for(unsigned pass=1;pass<=2;pass++)for(unsigned i=0;i<count;i++){
        unsigned ch=list[i],deadline=pass==1?(quickEntry?12500:21000):(quickEntry?9250:15500);
        if(pass==2 && !i){
            log_event("AREA_PASS1 ready=%u count=%u elapsed_ms=%u",ready,count,(unsigned)((now_us()-epoch)/1000));
            if(firstOnly){log_event("AREA_SKIPPED pass=2 reason=USER");goto finish;}
        }
        if(pass==2 && guide_parts(ch)==3)continue;
        if(stop()){result=CANCEL;goto finish;}
        if(timer_near()){log_event("AREA_YIELD pass=%u ch=%u",pass,ch);result=CANCEL;goto finish;}
        ui->channel=ch;
        area_progress(pass,i,count,ch,0,ready);
        bool locked=false,ack=false,change=started && pass==1;
        ++ui->scanned;
        if(!select_channel(ch,change,24,&locked,&ack)){result=PROBLEM;goto finish;}
        started|=ack;
        if(!locked){
            log_event("AREA_CH pass=%u ch=%u lock=0 ack=%u parts=%u",pass,ch,ack,guide_parts(ch));
            continue;
        }
        ++ui->found;
        if(!sample_receipt() || (!quickEntry && !prime_audio()) || (!change && !pause_us(350000)) ||
           !follow_up(change)){result=PROBLEM;goto finish;}
        guide_sweep(ch,pass);
        uint64_t begin=now_us();
        unsigned last=0;
        for(unsigned loops=0;;loops++){
            if(stop()){result=CANCEL;break;}
            unsigned ms=(unsigned)((now_us()-begin)/1000);
            bool complete=guide_parts(ch)==3;
            if(!area_shortcut())released=true;
            else if(released)firstOnly=true;
            if(pass==2 && firstOnly && !guide_busy()){
                log_event("AREA_SKIPPED pass=2 ch=%u reason=USER",ch);
                guide_end();goto finish;
            }
            if((complete || ms>=deadline) && !guide_busy())break;
            if(!guide_busy() && timer_near()){
                log_event("AREA_YIELD pass=%u ch=%u ms=%u",pass,ch,ms);
                result=CANCEL;break;
            }
            /* Do not shorten the wait on partial data, rejects, an unknown
             * network, or before the second-pass filter has been restored.
             * Every third scan gives a persistently empty service the entire
             * second window. R+L always uses both full windows. */
            bool deep=(deepList&(1u<<i))!=0;
            if(quickEntry && (shortList&(1u<<i)) && !guide_parts(ch) &&
               (pass==1 || !deep) && ms>=(pass==1?3250u:4000u) && guide_empty_confirmed(5)){
                if(deep)log_event("AREA_PROBE pass=%u ch=%u ms=%u",pass,ch,ms);
                else log_event("AREA_EARLY pass=%u ch=%u ms=%u",pass,ch,ms);
                break;
            }
            /* No extra limits on a new lineup or on stations known to
             * deliver late. Preserve the last two chances on the retry. */
            if(quickEntry && shortList && !(lateList&(1u<<i)) &&
               (pass==1 || (!deep && count>ready+2)) && !guide_parts(ch) &&
               ms>=(pass==1?7050u:5250u) && guide_blank_limit(pass==1?10:8)){
                log_event("AREA_LIMIT pass=%u ch=%u ms=%u",pass,ch,ms);
                break;
            }
            if(ms>deadline+2400 || loops>32000){result=PROBLEM;break;}
            guide_service(!complete && ms<deadline);
            if(guide_fault()){result=PROBLEM;break;}
            if(ms-last>=125 && !guide_busy()){
                last=ms;
                area_progress(pass,i,count,ch,ms/1000,ready);
            }
            if(!pause_us(guide_busy()?1050:8000)){result=PROBLEM;break;}
        }
        guide_end();
        unsigned mask=guide_parts(ch);
        log_event("AREA_CH pass=%u ch=%u lock=1 parts=%u ms=%u",pass,ch,mask,(unsigned)((now_us()-begin)/1000));
        if(mask==3){++ready;ui_se(UI_CUE(24));}
        if(result!=DONE)goto finish;
    }
finish:
    ready=0;
    for(unsigned i=0;i<count;i++){
        unsigned mask=guide_parts(list[i]);
        ready+=mask==3;partial+=mask==1 || mask==2;
    }
    log_event("AREA_END count=%u complete=%u partial=%u missing=%u cancelled=%u",count,ready,partial,count-ready-partial,interrupted || result==CANCEL);
    return result;
}
static enum Phase test(unsigned requested) {
    if(!phase(CHECK,"SESSION"))return SDFAIL;
    if(!slot_open())return slot_empty()?EMPTY:SESSION;
    uint32_t id=0;
    log_event("REQUEST system NTR card mode. Checking chip ID before any device control.");
    const uint64_t mark=now_us();
    if(!io(0xb8,0,0,0,&id)) {log_event("NTR_ID transfer incomplete");return SESSION;}
    log_event("NTR_ID value=%08lX expected=000007C2 elapsed_us=%u",
             (unsigned long)id,(unsigned)(now_us()-mark));
    if(id!=0x000007c2)return SESSION;
    if(!check_images())return MISMATCH;
    uint32_t confirm=0;
    if(!io(0xb8,0,0,0,&confirm) || confirm!=id)return SESSION;
    verified=true;
    if(warmTrial){
        uint32_t state=~0u,pending=~0u,video=~0u;
        if(stop())return CANCEL;
        bool ok=readreg(0x20e,&state) && state!=UINT32_MAX && (state&12u)==12u &&
                readreg(4,&video) && video!=UINT32_MAX && (video&256u) &&
                cc_count(&pending) && !pending;
        log_event("WARM_CHECK ch=%u state=%08lX video=%08lX pending=%lu ready=%u",requested,(unsigned long)state,(unsigned long)video,(unsigned long)pending,ok);
        if(!ok)return PROBLEM;
        return begin_live(requested);
    }
    if(!power_up()) {
        log_event("CONTROL_STOP stage=%s reads=%u writes=%u",ui->stage,reads,writes);
        return PROBLEM;
    }
    log_event("CONTROL_OK elapsed_us=%u",(unsigned)(now_us()-control_start));
    if(!log_ok() || !send_runtime())return PROBLEM;
    if(requested==SCAN_AREA)return collect_guide();
    return begin_live(requested);
}
void run_test(Report *r,unsigned channel) {
    *r=(Report){.state=CHECK,.channel=channel==SCAN_AREA?0:channel,.stage="SD"};
    ui=r;
    warmTrial=warmReady && quickEntry && channel>=13 && channel<=62;
    warmReady=false;
    player_reset();
    scratch=malloc(sizeof(*scratch));
    if(!scratch){r->error=ENOMEM;r->state=PROBLEM;r->stage="MEM";render(r);return;}
    io_error=0;seq=0;expected_size=0;queued=0;buffering=false;
    reads=writes=blocks=payload=failed_addr=0;
    best=(Candidate){0};
    preview_rank=total_samples=zero_count=black_count=passes=0;
    interrupted=verified=false;
    clock_fault=!start_clock();
    epoch=now_us();
    render(r);
    create_log(r);
    log_event("DSTV+ 1.24 TWL UNSJ01 rev0 run=%06u selected=%u (0=auto 63=area)",r->number,channel);
    log_event("CLOCK self_test=%s",clock_fault?"FAIL":"OK");
    log_event("Signal heuristic: register 32h equals 10 twice. AV results are candidates only.");
    if(log_ok()){
        timer_log_plan();
        shortList=deepList=lateList=0;
        if(!clock_fault && channel==SCAN_AREA && quickEntry)read_scan_history(r->number);
        if(clock_fault)r->stage="CLOCK";
        enum Phase result=clock_fault?CLOCKFAIL:test(channel);
        if(warmTrial && (result==NO_LOCK || result==PROBLEM) && !stop()){
            /* hold_log shares the runtime buffer. Flush, reopen and validate
             * the whole card again before any cold initialization. */
            verified=false;slot_close();flush_log();
            warmTrial=false;
            log_event("WARM_FALLBACK ch=%u cause=%s stage=%s",channel,names[result],r->stage);
            if(!stop())result=test(channel);
        }
        warmTrial=false;
        if(clock_fault)result=CLOCKFAIL;
        if(interrupted)result=CANCEL;
        verified=false;
        slot_close();
        flush_log();
        if(channel==SCAN_AREA && !clock_fault){
            r->areaMs=(unsigned)((now_us()-epoch)/1000);
            log_event("AREA_TIME elapsed_ms=%u route=%s",r->areaMs,quickEntry?"QUICK":"NORMAL");
        }
        if(channel!=SCAN_AREA)timer_aborted();
        r->state=result;
        if(failed_addr)log_event("READ_FAIL addr=%06X",failed_addr);
        log_event("PROBE_RESULT selections=%u hits=%u passes=%u probe_samples=%u black=%u zero=%u preview_ch=%u best_ch=%u best_mode=%s",
                  r->scanned,r->found,passes,total_samples,black_count,zero_count,r->previewCh,best.ch,
                  best.name?best.name:"NONE");
        log_event("TOTAL C1=%u C5=%u C3=%u input_bytes=%u payload_bytes=%u",reads,writes,blocks,blocks*512,payload);
        if(channel==SCAN_AREA)
            log_event("END status=%s stage=%s ch=%u",result==DONE?"AREA_FINISHED":names[result],r->stage,r->channel);
        else if(result==PLAYED || (r->stage && !strcmp(r->stage,"PLAY")))
            log_event("END status=%s stage=%s ch=%u frames=%u changed=%u active_pcm=%u",
                names[result],r->stage,r->channel,r->rounds,r->videos,r->audios);
        else log_event("END status=%s stage=%s ch=%u samples=%u video_changes=%u audio_changes=%u",
            names[result],r->stage,r->channel,r->rounds,r->videos,r->audios);
        verify_log();
    }
    if(!log_ok()){r->state=SDFAIL;r->error=(unsigned)io_error;}
    else {
        r->saved=true;
        bool sweep=channel==SCAN_AREA && r->state==DONE && r->found;
        bool clean=r->state==PLAYED && r->rounds && r->audios && cc_idle();
        warmReady=(sweep || clean) && !guide_busy() && !guide_fault() && !failed_addr;
    }
    free(scratch);scratch=NULL;
    render(r);
}

void run_receiver(Report *report,unsigned channel,bool quick){
    quickEntry=quick && channel!=0;
    run_test(report,channel);
    quickEntry=false;
}
