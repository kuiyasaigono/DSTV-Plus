/* DS-TV AV. One producer (player) and one lower-priority disk writer.
 * The SD thread never touches the player, the receiver or its timer.
 * Wire format overview: https://learn.microsoft.com/en-us/windows/win32/directshow/avi-riff-file-reference */
#include "player.h"
#include "record.h"
#include "schedule.h"
#include "ui.h"
extern const uint16_t _binary_caption_bin_start[];
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <time.h>
#include <calico/system/thread.h>
#define RECDIR "sd:/DSTVREC"

enum {
    W=256, H=144, Y0=(192-H)/2, RGB=W*H*2, PAIRS=RGB/4,
    I420=W*H*3/2, BATCH=131072, WINDOW=2*BATCH, TABLE=512,
    SAMPLES=2*PCM_SAMPLES, RATE=(LIVE_TPS+PCM_TIMER/64)/(PCM_TIMER/32),
    AUDIO=4*SAMPLES, HDR=512, PAD=512-16, SMALL=AUDIO+512,
    BIG=SMALL+I420, TARGET=16384, MAX_PACKETS=18000, HEADROOM=8*1024*1024
};
_Static_assert(RATE==47605 && BIG%512==0 && SMALL%512==0,"slot layout");
_Static_assert((uint64_t)(BIG+32)*MAX_PACKETS+HDR+8<0x7fffffff,"seek range");
typedef struct {
    uint32_t rgb[PAIRS], l[2*PCM_WORDS], r[2*PCM_WORDS];
    unsigned video;
    TVText cue;
} Packet;
_Static_assert(BIG<BATCH && (BATCH&(BATCH-1))==0 && WINDOW>=2*BATCH,"staging bounds");
static Packet *ring;
static unsigned capacity;
static uint32_t *out,*colours;
static bool warming,scanned,bookingIO;
static atomic_uint warmed;
static uint64_t preparedBytes;
static unsigned warmCost,warmError;
static void probe_space(void) {
    if(bookingIO){
        timer_io();
        atomic_store_explicit(&warmed,1,memory_order_release);
        return;
    }
    uint64_t start=now_us();
    struct statvfs info;
    if(!statvfs(LOGDIR,&info))
        preparedBytes=(uint64_t)info.f_bfree*(info.f_frsize?info.f_frsize:info.f_bsize);
    else warmError=errno?errno:EIO;
    warmCost=(unsigned)(now_us()-start);
    atomic_store_explicit(&warmed,1,memory_order_release);
}

/* Aligned single-writer counters. Reader releases a slot only when the
 * conversion and write have both finished. Producer owns the free tail. */
static struct {
    atomic_uint put, get, stop, done, number, problem;
    unsigned channel, delay, remote, blocks, peak, thinned, missed, lastFile;
    unsigned end, reportAt,withGenre,withCaption;
    uint64_t startUs,stopUs;
    bool started, active, picture, primed;
    /* Immutable recording origin. Do not infer it from who stopped the
     * recording or from the scheduler state after the writer drains. */
    const char *reason,*trigger,*clock;
    unsigned timerId;
    unsigned long startRtc,stopRtc;
    int offset;
} q;
static const char *record_mode(void){return q.timerId?"AUTO":"MANUAL";}
static struct {
    int fd, err;
    unsigned n, size, files, first, saved, full, maxUs, paused, budget, last;
    uint64_t total,ioBytes,elapsed,finishedUs;
    unsigned pending,offset,copied,bursts,calls,maxIo,openUs,spaceUs,colourUs,maxColour,firstUs;
    bool cached;
    unsigned char key[(MAX_PACKETS+7)/8];
    char path[48],textPath[48];
    unsigned filesTxt,rowsTxt,errorsTxt,missingTxt,usedTxt,clipRows;
    int txtFd;
    bool failedTxt;
    TVText lastText;
    char txt[16384];
} disk;
static Thread worker;
static uint8_t stack[16384] __attribute__((aligned(8)));
static unsigned nextFile=1,revision,channel;
static RecView notice;
static uint64_t expiry,lastKey;

static unsigned get(const atomic_uint *v) {return atomic_load_explicit(v,memory_order_acquire);}
static void put(atomic_uint *v,unsigned n) {atomic_store_explicit(v,n,memory_order_release);}
static unsigned seconds(unsigned n) {return (unsigned)((uint64_t)n*SAMPLES/RATE);}

static void id(unsigned char *p,const char *tag) { memcpy(p,tag,4); }
static void le32(unsigned char *p,unsigned x) {
    p[0]=x;p[1]=x>>8;p[2]=x>>16;p[3]=x>>24;
}
static void le16(unsigned char *p,unsigned x) {p[0]=x;p[1]=x>>8;}
static void chunk(unsigned char *p,const char *name,unsigned len) {
    id(p,name);le32(p+4,len);
}
static void list(unsigned char *p,const char *name,unsigned len) {
    chunk(p,"LIST",len);id(p+8,name);
}
static bool failure(int error) {
    if(!disk.err)disk.err=error?error:EIO;
    put(&q.problem,disk.err==ENOSPC?REC_FULL:REC_SD);
    return false;
}
static bool send_from(unsigned char *ptr,unsigned bytes) {
    while(bytes) {
        uint64_t start=now_us();
        ssize_t part=write(disk.fd,ptr,bytes);
        unsigned span=(unsigned)(now_us()-start);
        if(span>disk.maxIo)disk.maxIo=span;
        disk.elapsed+=span;
        ++disk.calls;
        if(part>0)disk.ioBytes+=(unsigned)part;
        if(part<=0)return failure(part<0?errno:EIO);
        bytes-=part;ptr+=part;
    }
    return true;
}
static bool send_data(unsigned bytes) {
    return send_from((unsigned char *)out,bytes);
}
/* Little-endian, planar I420 and interleaved PCM16. Time is
 * expressed in exact PCM sample frames, with no 15 fps rounding drift.
 * Keep the first movie chunk at a sector boundary. */
static bool header(bool indexed) {
    unsigned char *p=(unsigned char *)out;
    unsigned n=disk.n;
    unsigned length=HDR+disk.size+(indexed?8+n*32:0);
    memset(p,0,HDR);
    chunk(p,"RIFF",length-8);id(p+8,"AVI ");
    list(p+12,"hdrl",292);
    chunk(p+24,"avih",56);
    le32(p+32,(unsigned)((1000000ULL*SAMPLES+RATE/2)/RATE));
    le32(p+36,(BIG+32)*15);
    le32(p+44,0x100|(indexed?0x10:0));
    le32(p+48,n);le32(p+56,2);le32(p+60,I420);
    le32(p+64,W);le32(p+68,H);
    list(p+88,"strl",116);chunk(p+100,"strh",56);
    id(p+108,"vids");id(p+112,"I420");
    le32(p+128,SAMPLES);le32(p+132,RATE);le32(p+140,n);
    le32(p+144,I420);le32(p+148,~0u);le16(p+160,W);le16(p+162,H);
    chunk(p+164,"strf",40);
    le32(p+172,40);le32(p+176,W);le32(p+180,H);
    le16(p+184,1);le16(p+186,12);id(p+188,"I420");le32(p+192,I420);
    list(p+212,"strl",92);chunk(p+224,"strh",56);
    id(p+232,"auds");le32(p+252,4);le32(p+256,RATE*4);
    le32(p+264,n*SAMPLES);le32(p+268,AUDIO);
    le32(p+272,~0u);le32(p+276,4);
    chunk(p+288,"strf",16);
    le16(p+296,1);le16(p+298,2);le32(p+300,RATE);
    le32(p+304,RATE*4);le16(p+308,4);le16(p+310,16);
    chunk(p+312,"JUNK",HDR-332);
    /* Reserved bytes inside JUNK. Old readers and standard players ignore them. */
    id(p+320,"DS11");le32(p+324,q.channel);
    le32(p+328,q.delay);
    le32(p+332,q.remote);
    list(p+HDR-12,"movi",4+disk.size);
    return send_data(HDR);
}
static bool write_index(void) {
    unsigned char *p=(unsigned char *)out;
    unsigned at=8,pos=4;
    chunk(p,"idx1",disk.n*32);
    for(unsigned i=0;i<disk.n;i++) {
        unsigned bytes=(disk.key[i>>3]&(1u<<(i&7)))?I420:0;
        chunk(p+at,"00dc",bytes?16:0);
        le32(p+at+8,pos);le32(p+at+12,bytes);
        chunk(p+at+16,"01wb",16);
        le32(p+at+24,pos+8+bytes);le32(p+at+28,AUDIO);
        pos+=SMALL+bytes;
        at+=32;
        if(at>=32768) {
            if(!send_data(at))return false;
            at=0;
        }
    }
    return !at || send_data(at);
}
/* Two windows let us advance the start of the pending tail in place.
 * Keep the file offset aligned after the first (header-sized) prefix.
 * On an I/O error do not consume any bytes: seal_tail can still recover
 * the committed part of this range without including the newest packet. */
static bool stage(unsigned bytes) {
    unsigned have=disk.pending+bytes;
    unsigned prefix=disk.size==disk.pending?HDR:0;
    unsigned flush=(have+prefix)&~(BATCH-1u);
    if(flush) {
        flush-=prefix;
        if(!send_from((unsigned char *)out+disk.offset,flush))return false;
        ++disk.bursts;
        have-=flush;
        disk.offset+=flush;
        if(!have)disk.offset=0;
        else if(disk.offset+BATCH>WINDOW) {
            memmove(out,(unsigned char *)out+disk.offset,have);
            disk.copied+=have;
            disk.offset=0;
        }
    }
    disk.pending=have;
    return true;
}
static void seal_tail(void) {
    if(!disk.pending)return;
    unsigned done=disk.size-disk.pending;
    /* A failed large write can leave a prefix of an earlier, accepted
     * packet unwritten. Retry just those accepted bytes once in smaller
     * pieces. Never count the failed new packet or clear the error. */
    unsigned char *tail=(unsigned char *)out+disk.offset;
    if(!disk.err && send_from(tail,disk.pending))done=disk.size;
    else if(lseek(disk.fd,HDR+done,SEEK_SET)==(off_t)(HDR+done)) {
        while(done<disk.size) {
            unsigned take=disk.size-done;
            if(take>32768)take=32768;
            if(!send_from(tail,take))break;
            done+=take;tail+=take;
        }
    }
    while(disk.n && disk.size>done) {
        --disk.n;
        bool picture=(disk.key[disk.n>>3]&(1u<<(disk.n&7)))!=0;
        disk.size-=SMALL+(picture?I420:0);
        if(picture)--disk.full;
    }
    disk.pending=disk.offset=0;
}
/* The writer owns the sidecar. Flush only when its buffer fills or
 * after the AVI closes. A text error must not invalidate the movie. */
static void text_fail(void){
    if(!disk.failedTxt)++disk.errorsTxt;
    disk.failedTxt=true;
}
static void text_flush(void){
    if(disk.failedTxt || !disk.usedTxt)return;
    if(disk.txtFd<0){
        disk.txtFd=open(disk.textPath,O_CREAT|O_EXCL|O_WRONLY,0666);
        if(disk.txtFd<0){text_fail();return;}
    }
    for(unsigned n=0;n<disk.usedTxt;){
        ssize_t k=write(disk.txtFd,disk.txt+n,disk.usedTxt-n);
        if(k<=0){text_fail();return;}
        n+=(unsigned)k;
    }
    disk.usedTxt=0;
}
static void text_start(unsigned num){
    disk.clipRows=0;disk.txtFd=-1;disk.failedTxt=false;
    disk.lastText.count=0;
    disk.usedTxt=snprintf(disk.txt,sizeof disk.txt,"\xef\xbb\xbf" "DSTV+ 1.24   R%06u.AVI   %02uch\r\n\r\n",num,q.channel);
}
static void text_close(bool saved){
    if(saved){
        if(!disk.clipRows){
            static const char empty[]="この録画では字幕を受信できませんでした。\r\n";
            memcpy(disk.txt+disk.usedTxt,empty,sizeof empty-1);disk.usedTxt+=sizeof empty-1;
        }
        text_flush();
    }
    if(disk.txtFd>=0 && close(disk.txtFd))text_fail();
    disk.txtFd=-1;
    if(saved && !disk.failedTxt){++disk.filesTxt;disk.rowsTxt+=disk.clipRows;}
}
static void text_add(const TVText *c,unsigned packet){
    if(disk.failedTxt)return;
    if(!c->count){disk.lastText.count=0;return;}
    if(disk.lastText.count==c->count && !memcmp(disk.lastText.rows,c->rows,3) &&
        !memcmp(disk.lastText.text,c->text,2*c->count))return;
    memcpy(&disk.lastText,c,8+2*c->count);
    /* 90 BMP characters, 3 row endings, timestamp and separator. */
    if(sizeof disk.txt-disk.usedTxt<320)text_flush();
    if(disk.failedTxt)return;
    unsigned ms=(unsigned)(((uint64_t)packet*SAMPLES*1000+RATE/2)/RATE);
    char *p=disk.txt+disk.usedTxt;
    p+=snprintf(p,32,"[%02u:%02u:%02u.%03u]\r\n",ms/3600000,ms/60000%60,ms/1000%60,ms%1000);
    for(unsigned j=0,k=0;j<3;j++){
        if(!c->rows[j])continue;
        for(unsigned i=0;i<c->rows[j];i++){
            unsigned g=c->text[k++];
            unsigned u=g<96+94*94?_binary_caption_bin_start[JP_UNICODE-JP_INDEX+g]:0x25a1;
            if(u==0x25a1)++disk.missingTxt;
            if(u<128)*p++=u;
            else{
                if(u>=2048){*p++=0xe0|(u>>12);*p++=0x80|((u>>6)&63);}
                else *p++=0xc0|(u>>6);
                *p++=0x80|(u&63);
            }
        }
        *p++='\r';*p++='\n';
    }
    *p++='\r';*p++='\n';
    disk.usedTxt=(unsigned)(p-disk.txt);++disk.clipRows;
}
static bool close_file(void) {
    if(disk.fd<0)return !disk.err;
    seal_tail();
    bool ok=disk.n!=0;
    unsigned expected=HDR+disk.size;
    /* A failed partial write must not be counted. Try to seal all
     * complete packets even if the index or the next packet failed. */
    if(ok && disk.err && lseek(disk.fd,expected,SEEK_SET)!=(off_t)expected)ok=false;
    if(ok) {
        bool indexed=write_index();
        if(indexed)expected+=8+32*disk.n;
        if(disk.err) {
            /* Short writes can leave a partial chunk beyond the index.
             * Only trim this new recording, never a pre-existing file. */
            off_t tail=lseek(disk.fd,0,SEEK_END);
            if(tail>(off_t)expected && ftruncate(disk.fd,expected)!=0)ok=false;
        }
        if(lseek(disk.fd,0,SEEK_SET)!=0) { failure(errno);ok=false; }
        if(ok && !header(indexed))ok=false;
    }
    if(close(disk.fd)!=0){failure(errno);ok=false;}
    disk.fd=-1;
    if(ok) {
        struct stat st;
        if(stat(disk.path,&st) || st.st_size!=(off_t)expected){text_close(false);return failure(EIO);}
        disk.total+=expected;
        disk.saved+=disk.n;
        disk.last=get(&q.number);
        ++disk.files;
    }
    text_close(ok);
    return ok && !disk.err;
}
static bool open_file(void) {
    if(!disk.files) {
        if(mkdir(RECDIR,0777) && errno!=EEXIST)return failure(errno);
        uint64_t begin=now_us();
        uint64_t room=preparedBytes;
        disk.cached=room!=0;
        if(room)preparedBytes=0;
        else {
            struct statvfs info;
            if(statvfs(RECDIR,&info))return failure(errno);
            room=(uint64_t)info.f_bfree*(info.f_frsize?info.f_frsize:info.f_bsize);
        }
        disk.spaceUs=(unsigned)(now_us()-begin);
        if(room<HEADROOM+BIG+HDR+40)return failure(ENOSPC);
        /* Budget in 512-byte units. Round each packet and file down
         * conservatively for index, directory and allocation overhead. */
        uint64_t units=(room-HEADROOM)/512;
        disk.budget=units>0xfffffffeu?0xfffffffeu:(unsigned)units;
    }
    if(disk.budget<=BIG/512+256)return failure(ENOSPC);
    disk.budget-=256;
    while(nextFile<=999999) {
        unsigned idn=nextFile++;
        snprintf(disk.path,sizeof(disk.path),RECDIR "/R%06u.AVI",idn);
        struct stat st;
        if(!stat(disk.path,&st))continue;
        if(errno!=ENOENT)return failure(errno);
        snprintf(disk.textPath,sizeof(disk.textPath),RECDIR "/R%06u.txt",idn);
        if(!stat(disk.textPath,&st))continue;
        if(errno!=ENOENT)return failure(errno);
        disk.fd=open(disk.path,O_CREAT|O_EXCL|O_WRONLY,0666);
        if(disk.fd<0) {
            if(errno==EEXIST)continue;
            return failure(errno);
        }
        disk.n=disk.size=disk.pending=disk.offset=0;
        text_start(idn);
        if(!disk.files)disk.first=idn;
        memset(disk.key,0,sizeof(disk.key));
        if(!header(false))return false;
        put(&q.number,idn);
        return true;
    }
    return failure(EEXIST);
}
/* Put Y above the chroma lanes. The group sum can then discard Y by
 * unsigned wrap instead of masking it on every pixel. Each U/V sum
 * including rounding stays below 1024. Top byte is the original Y.
 * Mirror the high half so the receiver's opacity bit needs no mask. */
static unsigned lut(unsigned y,int u,int v) {
    return (y<<20) | (unsigned)u | ((unsigned)v<<10);
}
static void make_colours(void) {
    for(unsigned i=0;i<256;i++) {
        int r=(i&31)*255/31,g=((i>>5)*8)+(i>>7);
        colours[i]=lut((66*r+129*g+8)/16,64+((-38*r-74*g+128)>>8),32+((112*r-94*g+128)>>8));
    }
    for(unsigned i=0;i<128;i++) {
        int g=(i&3)*66,b=(i>>2)*255/31;
        colours[384+i]=colours[256+i]=lut(16*16+8+((129*g+25*b)/16),64+((-74*g+112*b+128)>>8),96+((-94*g-18*b+128)>>8));
    }
}
static inline unsigned lookup(const uint32_t *low,const uint32_t *high,unsigned pixel) {
    return low[pixel&255]+high[(pixel>>8)&255];
}
static void convert420(unsigned char *restrict p,const uint32_t *restrict src) {
    unsigned char *u=p+W*H,*v=u+W*H/4;
    const uint32_t *low=colours,*high=low+256;
    for(unsigned y=0;y<H;y+=2) {
        uint16_t *row0=(uint16_t *)(void *)(p+y*W);
        uint16_t *row1=row0+W/2;
        for(unsigned x=0;x<W/2;x++) {
            uint32_t a=src[x],b=src[W/2+x];
            unsigned l=lookup(low,high,a),r=lookup(low,high,a>>16);
            unsigned m=lookup(low,high,b),n=lookup(low,high,b>>16);
            row0[x]=(uint16_t)((l>>24)|((r>>24)<<8));
            row1[x]=(uint16_t)((m>>24)|((n>>24)<<8));
            unsigned chroma=l+r+m+n+2u+(2u<<10);
            *u++=(unsigned char)(chroma>>2);
            *v++=(unsigned char)(chroma>>12);
        }
        src+=W;
    }
}
static bool append(const Packet *src) {
    if(disk.fd>=0 && disk.n>=TARGET && src->video && !close_file())return false;
    if(disk.fd<0) {
        uint64_t start=now_us();
        bool ok=open_file();
        disk.openUs+=(unsigned)(now_us()-start);
        if(!ok)return false;
    }
    if(disk.n>=MAX_PACKETS || (!disk.n && !src->video))return failure(EOVERFLOW);
    unsigned bytes=src->video?I420:0;
    unsigned cost=(SMALL+bytes)/512+1;
    if(cost>disk.budget)return failure(ENOSPC);
    unsigned char *p=(unsigned char *)out+disk.offset+disk.pending;
    chunk(p,"00dc",bytes);
    if(bytes) {
        uint64_t start=now_us();
        convert420(p+8,src->rgb);
        unsigned us=(unsigned)(now_us()-start);
        if(us>disk.maxColour)disk.maxColour=us;
        disk.colourUs+=us;
        disk.key[disk.n>>3]|=1u<<(disk.n&7);
    }
    p+=8+bytes;
    chunk(p,"01wb",AUDIO);
    uint32_t *stereo=(uint32_t *)(void *)(p+8);
    for(unsigned i=0;i<SAMPLES/2;i++) {
        uint32_t a=src->l[i],b=src->r[i];
        stereo[2*i]=(a&65535u)|(b<<16);
        stereo[2*i+1]=(a>>16)|(b&0xffff0000u);
    }
    p+=8+AUDIO;
    /* The existing padding carries a seek-independent TV snapshot,
     * including held frames. No new AVI bytes, streams or extra reads. */
    _Static_assert(sizeof(TVText)+4<=PAD-8,"AVI padding");
    chunk(p,"JUNK",PAD-8);memset(p+8,0,PAD-8);
    id(p+8,"TV23");memcpy(p+12,&src->cue,8+src->cue.count*2);
    if(!stage(SMALL+bytes))return false;
    text_add(&src->cue,disk.n);
    disk.size+=SMALL+bytes;
    disk.budget-=cost;
    ++disk.n;
    if(bytes)++disk.full;
    return true;
}
static bool writer_step(void) {
    unsigned n=get(&q.get);
    bool stop=get(&q.stop);
    if(n!=get(&q.put)) {
        uint64_t begin=now_us();
        bool ok=append(ring+n%capacity);
        unsigned cost=(unsigned)(now_us()-begin);
        if(n==0)disk.firstUs=cost;
        if(cost>disk.maxUs)disk.maxUs=cost;
        if(cost>100000)++disk.paused;
        if(ok) {
            put(&q.get,n+1);
            return true;
        }
    } else if(!stop) {
        threadSleep(1200);
        return true;
    }
    close_file();
    disk.finishedUs=now_us();
    put(&q.done,1);
    return false;
}
static int writer(void *arg) {
    if(arg)probe_space();
    else while(writer_step()){}
    return 0;
}
static void begin_thread(bool prepare) {
    threadPrepare(&worker,writer,prepare?(void *)&warmed:NULL,stack+sizeof(stack),MAIN_THREAD_PRIO+1);
    threadAttachLocalStorage(&worker,NULL);
    threadStart(&worker);
}
static void join_thread(void) { threadJoin(&worker); }

void rec_release(void) {
    if(warming || q.started)return;
    free(ring);ring=NULL;out=colours=NULL;capacity=0;
}
void rec_init(void) {
    notice=(RecView){0};
    scanned=warming=false;
    preparedBytes=warmCost=warmError=0;
    revision=lastKey=0;
    if(ring)return;
    /* Reserve heap only when TWL memory is available, leaving room for
     * FAT, standard I/O and the display. Never enlarge the NTR image. */
    static const unsigned choices[]={96,80,64,48,32,16,8};
    for(unsigned j=0;j<sizeof(choices)/sizeof(choices[0]);j++) {
        unsigned n=choices[j];
        size_t len=n*sizeof(Packet)+BIG+WINDOW+32+TABLE*4;
        void *test=malloc(len+256*1024);
        if(!test)continue;
        free(test);
        ring=malloc(len);
        if(!ring)continue;
        capacity=n;
        out=(uint32_t *)(((uintptr_t)(ring+n)+31)&~(uintptr_t)31);
        colours=out+(BIG+WINDOW)/4;
        make_colours();
        break;
    }
}
void rec_channel(unsigned ch) {channel=ch;lastKey=0;scanned=false;preparedBytes=warmCost=warmError=0;}
bool rec_busy(void) {return q.started;}
bool rec_capturing(void) {return q.active;}
/* Don't borrow the SI port on behalf of an overloaded or closing writer.
 * Only use published queue indices from the receiver thread. */
bool rec_filter_window(void) {
    if(warming || timer_pending())return false;
    if(!q.started)return true;
    return q.active && !get(&q.problem) && get(&q.put)-get(&q.get)<capacity/4;
}
/* Keep complete, published packets, the open files and the original
 * manual/timer ownership. Never splice half an audio packet to new PCM. */
void rec_discontinuity(void){
    if(!q.active)return;
    log_event("REC_GAP ch=%u at_packet=%u partial_pcm=%u mode=%s timer_id=%u",
              q.channel,get(&q.put),q.blocks,record_mode(),q.timerId);
    q.blocks=0;q.picture=q.primed=false;
}
static void check_prepare(bool wait) {
    if(!warming || (!wait && !get(&warmed)))return;
    join_thread();
    warming=false;
    if(bookingIO){
        bookingIO=false;timer_commit();
        if(q.started)begin_thread(false);
        return;
    }
    log_event("SD_PREP ch=%u time_us=%u free_mib=%lu errno=%u queued=%u",
              channel,warmCost,(unsigned long)(preparedBytes>>20),warmError,q.started?get(&q.put):0);
    if(q.started)begin_thread(false);
}
static void stop_input(unsigned end,const char *reason) {
    if(!q.active)return;
    q.active=false;
    q.end=end;q.reason=reason;q.stopUs=now_us();
    q.stopRtc=(unsigned long)time(NULL);
    put(&q.stop,1);
    ++revision;
}
static void reap(void) {
    join_thread();
    q.started=false;
    unsigned state=get(&q.problem);
    if(!state)state=!disk.saved?REC_SHORT:q.end;
    if(!state)state=REC_SAVED;
    notice=(RecView){state,disk.last,seconds(disk.saved)};
    expiry=stream_ticks()+LIVE_TPS*(state==REC_SAVED?5:9);
    ++revision;
    const char *status=state==REC_SAVED?"OK":state==REC_SLOW?"SLOW":
                       state==REC_FULL?"FULL":state==REC_SHORT?"SHORT":"SD";
    log_event("REC_IO ch=%u format=I420 cached=%u space_us=%u open_us=%u first_us=%u batches=%u calls=%u "
              "io_max_us=%u avg_colour_us=%u max_colour_us=%u io_kib_s=%lu",
              q.channel,disk.cached,disk.spaceUs,disk.openUs,disk.firstUs,disk.bursts,disk.calls,
              disk.maxIo,disk.full?disk.colourUs/disk.full:0,disk.maxColour,
              (unsigned long)(disk.elapsed?disk.ioBytes*1000000ULL/disk.elapsed/1024:0));
    uint64_t span=disk.finishedUs>q.startUs?disk.finishedUs-q.startUs:0;
    uint64_t drain=disk.finishedUs>q.stopUs?disk.finishedUs-q.stopUs:0;
    log_event("REC_RATE ch=%u batch_kib=%u table_bytes=%u copy_kib=%u total_ms=%lu drain_ms=%lu "
              "wall_kib_s=%lu image_pct10=%u io_ms=%lu colour_ms=%lu",
              q.channel,BATCH/1024,TABLE*4,disk.copied/1024,(unsigned long)(span/1000),(unsigned long)(drain/1000),
              (unsigned long)(span?disk.total*1000000ULL/span/1024:0),
              disk.saved?(unsigned)((uint64_t)disk.full*1000/disk.saved):0,
              (unsigned long)(disk.elapsed/1000),(unsigned long)(disk.colourUs/1000));
    log_event("REC_META ch=%u first=%06u last=%06u packets=%u genre=%u captions=%u",
              q.channel,disk.first,disk.last,get(&q.put),q.withGenre,q.withCaption);
    log_event("REC_TXT first=%06u last=%06u txt_files=%u cues=%u placeholders=%u errors=%u encoding=UTF-8",
              disk.first,disk.last,disk.filesTxt,disk.rowsTxt,disk.missingTxt,disk.errorsTxt);
    log_event("REC_END ch=%u result=%s reason=%s first=%06u last=%06u files=%u packets=%u "
              "saved=%u seconds=%u images=%u thin=%u hold=%u spare_pcm=%u peak_q=%u "
              "write_max_us=%u over100ms=%u bytes_hi=%lu bytes_lo=%lu errno=%u "
              "mode=%s trigger=%s timer_id=%u clock=%s offset_s=%d start_rtc=%lu stop_rtc=%lu",
              q.channel,status,q.reason?q.reason:"DISK",disk.first,disk.last,disk.files,get(&q.put),
              disk.saved,seconds(disk.saved),disk.full,q.thinned,q.missed,q.blocks,q.peak,
              disk.maxUs,disk.paused,(unsigned long)(disk.total>>32),(unsigned long)(uint32_t)disk.total,
              (unsigned)disk.err,record_mode(),q.trigger,q.timerId,q.clock,q.offset,q.startRtc,q.stopRtc);
}
void rec_poll(void) {
    /* A free-cluster scan took seconds on the test SD. Warm it once in
     * spare LIVE cycles, after the diagnostic log has switched to RAM. */
    if(!warming && !q.started && timer_pending()){
        bookingIO=warming=true;put(&warmed,0);begin_thread(true);
    }
    if(!warming && !scanned && !q.started && ring) {
        scanned=warming=true;
        put(&warmed,0);
        begin_thread(true);
    }
    check_prepare(false);
    if(!q.started || warming)return;
    if(get(&q.problem))stop_input(REC_SD,"DISK");
    if(get(&q.done)) {
        stop_input(REC_SD,"DISK");
        reap();
        return;
    }
    unsigned no=get(&q.number);
    unsigned count=get(&q.put);
    if(count>=q.reportAt) {
        unsigned completed=get(&q.get);
        log_event("REC_PROGRESS ch=%u clip=%06u packets=%u written=%u peak_q=%u hold=%u thin=%u",
                  q.channel,no,count,completed,q.peak,q.missed,q.thinned);
        q.reportAt=count+450;
    }
    if(no!=q.lastFile) {
        ++revision;
        q.lastFile=no;
        log_event("REC_FILE ch=%u file=R%06u.AVI packet=%u mode=%s trigger=%s timer_id=%u clock=%s",
                  channel,no,get(&q.get),record_mode(),q.trigger,q.timerId,q.clock);
    }
}
static void start_recording(unsigned timerId,const char *trigger) {
    Booking plan=timerId?timer_item(timerId-1):(Booking){0};
    const char *clock=timerId?(plan.clock?"TV":"RTC"):"NONE";
    if(!ring) {
        notice=(RecView){REC_RAM,0,0};expiry=lastKey+LIVE_TPS*9;
        ++revision;
        log_event("REC_END ch=%u result=RAM mode=%s trigger=%s timer_id=%u clock=%s",
                  channel,timerId?"AUTO":"MANUAL",trigger,timerId,clock);
        return;
    }
    memset(&q,0,sizeof(q));
    atomic_init(&q.put,0);atomic_init(&q.get,0);atomic_init(&q.problem,0);
    atomic_init(&q.number,0);atomic_init(&q.stop,0);atomic_init(&q.done,0);
    memset(&disk,0,sizeof(disk));disk.fd=-1;
    q.timerId=timerId;q.trigger=trigger;q.clock=clock;q.offset=timer_offset(plan.clock);
    q.startRtc=(unsigned long)time(NULL);
    q.channel=channel;q.delay=avsync_ms();q.remote=station(channel)->remote;
    q.reportAt=450;q.startUs=now_us();
    q.active=q.started=true;
    notice=(RecView){0};
    ++revision;
    log_event("REC_BEGIN ch=%u dir=" RECDIR " width=%u height=%u pcm_hz=%u samples=%u queue=%u split=%u delay_ms=%u format=I420 "
              "mode=%s trigger=%s timer_id=%u clock=%s offset_s=%d start_rtc=%lu",
              channel,W,H,RATE,SAMPLES,capacity,TARGET,avsync_ms(),record_mode(),q.trigger,q.timerId,q.clock,q.offset,q.startRtc);
    if(!warming)begin_thread(false);
}
void rec_toggle(bool startButton) {
    uint64_t t=stream_ticks();
    if(timer_pending())return;
    if((lastKey && t-lastKey<LIVE_TPS/3) || (q.started && !q.active))return;
    lastKey=t;
    const char *key=startButton?"START":"TOUCH";
    if(q.active)stop_input(REC_SAVED,key);
    else start_recording(0,key);
}
bool rec_timer_start(unsigned timerId) {
    if(q.started || timer_pending() || !timerId || timerId>TIMER_COUNT)return false;
    lastKey=stream_ticks();
    start_recording(timerId,"TIMER");
    return q.active;
}
bool rec_timer_stop(void) {
    if(!q.started || !q.active)return false;
    stop_input(REC_SAVED,"TIMER");
    return true;
}
void rec_video(const uint32_t *frame) {
    if(!q.active || q.picture || get(&q.problem))return;
    unsigned n=get(&q.put),depth=n-get(&q.get);
    if(depth>=capacity){stop_input(REC_SLOW,"QUEUE");return;}
    /* Ease into thinning on a sustained backlog. Continue to store
     * every PCM block and retain the emergency tier for slow cards. */
    unsigned load=depth*8/capacity;
    bool drop=load>=7?(n&3)!=0:load>=6?(n&1)!=0:
              load>=5?(n%3)==2:load>=4?(n&3)==3:false;
    if(drop) {
        ++q.thinned;
        return;
    }
    memcpy(ring[n%capacity].rgb,frame+Y0*(W/2),RGB);
    q.picture=q.primed=true;
}
void rec_audio(const uint32_t *l,const uint32_t *r) {
    if(!q.active || !q.primed || get(&q.problem))return;
    unsigned n=get(&q.put),depth=n-get(&q.get);
    if(depth>=capacity){stop_input(REC_SLOW,"QUEUE");return;}
    Packet *slot=ring+n%capacity;
    memcpy(slot->l+q.blocks*PCM_WORDS,l,PCM_WORDS*4);
    memcpy(slot->r+q.blocks*PCM_WORDS,r,PCM_WORDS*4);
    if(++q.blocks<2)return;
    /* A zero-size video chunk holds the previous picture for exactly
     * one slot. Never remove samples or stretch the recording clock. */
    cc_snapshot(&slot->cue);
    if(slot->cue.genre<12)++q.withGenre;
    if(slot->cue.count)++q.withCaption;
    slot->video=q.picture;
    if(!q.picture)++q.missed;
    q.picture=false;q.blocks=0;
    if(depth+1>q.peak)q.peak=depth+1;
    put(&q.put,n+1);
}
bool rec_pause(void) {
    if(!q.started && !warming)return delay_us(650);
    threadSleep(650);
    return true;
}
void rec_finish(const char *reason) {
    if(warming) {
        if(q.started)stop_input(REC_SAVED,reason);
        show_saving();
        check_prepare(true);
    }
    /* A lid close or stream error may arrive between input and rec_poll. */
    if(timer_pending()){timer_io();timer_commit();}
    if(!q.started)return;
    stop_input(REC_SAVED,reason);
    show_saving();
    reap();
}
unsigned rec_revision(void) {return revision;}
RecView rec_view(void) {
    if(q.started) {
        unsigned no=get(&q.number);
        return (RecView){q.active?(no?REC_ACTIVE:REC_STARTING):REC_SAVING,no,seconds(get(&q.put))};
    }
    if(notice.state && stream_ticks()<expiry)return notice;
    return (RecView){0};
}
RecView rec_result(void) {return notice;}
