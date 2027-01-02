/* Read-only player for finalized DS-TV AV AVI files. The AVI index, chunks
 * and the PCM clock must agree before a packet can be displayed. */
#include "player.h"
#include "replay.h"
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#ifndef RECDIR
#define RECDIR "sd:/DSTVREC"
#endif
enum { CELLS=32, PREP=8, AHEAD=13, NS=3200, AUDIO=12800, MINIMUM=13312, YUV=55296, RGB=73728,
       MAX=18000, PERIOD=AUDIO_PERIOD*2, OLD_WAIT=13, FRAMES=AHEAD+1 };
_Static_assert(AHEAD+OLD_WAIT+2<CELLS,"separate output from queued sound");
typedef struct {
 uint32_t left[CELLS][NS/2],right[CELLS][NS/2];
 /* The PCM ring must absorb OLD_WAIT. Video only needs the visible
  * frame plus lookahead. A hold references the same image slot. */
 uint32_t images[FRAMES][RGB/4];
 uint8_t ref[CELLS];
 TVText cue[CELLS];
 uint32_t offsets[MAX+1];
 uint8_t data[MINIMUM+RGB];
} Buffer;
static Buffer *buf;
static int fd=-1;
static Replay r;
static unsigned length,limit,origin,loaded,first,leadSlots,retired,shown;
static char record[64];
static unsigned seeks,pauses,reads,draws,worstDecode;
static unsigned writeImage,lastImage,holds;
_Static_assert(PREP<=AHEAD && FRAMES>AHEAD,"video queue");
static unsigned u32(const uint8_t *p){
 return p[0]|(p[1]<<8)|(p[2]<<16)|((unsigned)p[3]<<24);
}
static bool full(void *dst,unsigned n){
 uint8_t *p=dst;
 while(n){
  ssize_t k=read(fd,p,n);if(k<=0)return false;
  p+=k;n-=(unsigned)k;
 }
 return true;
}
static int newer(const void *p,const void *q){
 unsigned x=*(const unsigned *)p,y=*(const unsigned *)q;
 return x<y?1:x>y?-1:0;
}
static unsigned lastMovieLog;
static int listError;
unsigned replay_log_id(void){return lastMovieLog;}
static unsigned new_log(const char *prefix,char *path){
 if(mkdir(LOGDIR,0777) && errno!=EEXIST)return 0;
 for(unsigned i=1;i<=999999;i++){
  snprintf(path,64,LOGDIR "/%s%06u.LOG",prefix,i);
  struct stat st;
  if(!stat(path,&st))continue;
  if(errno!=ENOENT)return 0;
  int f=open(path,O_WRONLY|O_CREAT|O_EXCL,0666);
  if(f<0){if(errno==EEXIST)continue;return 0;}
  close(f);return i;
 }
 return 0;
}
static void list_log(unsigned count,const unsigned *ids){
 char path[64];lastMovieLog=0;
 if(!new_log("RL",path))return;
 FILE *f=fopen(path,"ab");if(!f)return;
 fprintf(f,"DSTV+ 1.24 REPLAY_LIST count=%u error=%d newest=%u\n",count,listError,count?ids[0]:0);
 fclose(f);
}
unsigned movies(unsigned **out){
 *out=NULL;
 listError=0;
 DIR *d=opendir(RECDIR);
 if(!d){listError=errno;list_log(0,NULL);return 0;}
 unsigned n=0,capacity=0;
 struct dirent *item;
 while((item=readdir(d))){
  const char *s=item->d_name;
  if(strlen(s)!=11 || (*s!='R' && *s!='r') || strcasecmp(s+7,".avi"))continue;
  unsigned v=0;
  for(unsigned i=1;i<7;i++){
   if(s[i]<'0' || s[i]>'9'){v=0;break;}
   v=v*10+(s[i]-'0');
  }
  if(!v)continue;
  if(n==capacity){
   unsigned cap=capacity?capacity*2:64;
   unsigned *p=realloc(*out,cap*sizeof(unsigned));if(!p){listError=ENOMEM;break;}
   *out=p;capacity=cap;
  }
  (*out)[n++]=v;
 }
 closedir(d);
 if(n)qsort(*out,n,sizeof(unsigned),newer);
 list_log(n,*out);
 return n;
}
static bool open_movie(unsigned num,Movie *m){
 char path[48];snprintf(path,sizeof(path),RECDIR "/R%06u.AVI",num);
 fd=open(path,O_RDONLY);if(fd<0)return false;
 uint8_t h[512];
 struct stat st;
 if(fstat(fd,&st)!=0 || st.st_size<520 || st.st_size>0x7fffffff || !full(h,512))return false;
 length=(unsigned)st.st_size;
 if(memcmp(h,"RIFF",4)||memcmp(h+8,"AVI ",4)||memcmp(h+108,"vids",4)||memcmp(h+232,"auds",4)
    ||memcmp(h+508,"movi",4)||u32(h+4)!=length-8||u32(h+128)!=NS||u32(h+132)!=47605
    ||u32(h+56)!=2||u32(h+176)!=256||u32(h+180)!=144||u32(h+296)!=0x20001
    ||u32(h+300)!=47605||u32(h+304)!=190420||u32(h+308)!=0x100004)return false;
 unsigned n=u32(h+48);
 if(!n||n>MAX||u32(h+140)!=n||u32(h+264)!=n*NS||length<520+(MINIMUM+32)*n
    ||u32(h+504)!=length-516-32*n)return false;
 bool old=u32(h+188)==0 && h[186]==16 && h[187]==0 && u32(h+192)==RGB;
 if(!old && (memcmp(h+112,"I420",4)||memcmp(h+188,"I420",4)||u32(h+192)!=YUV||h[186]!=12||h[187]))return false;
 r.n=n;r.old=old;r.ch=0;r.delay=old?874:0;
 if(!memcmp(h+320,"DS11",4) && u32(h+324)>=13 && u32(h+324)<=62){
  r.ch=u32(h+324);r.delay=u32(h+328);
 }
 *m=(Movie){num,(n*NS+23802)/47605,r.ch,old,true};return true;
}
Movie movie_info(unsigned num){
 Movie m={.id=num};open_movie(num,&m);
 if(fd>=0){close(fd);fd=-1;}
 return m;
}
static bool read_index(void){
 unsigned base=length-8-32*r.n;
 uint8_t *p=buf->data;
 if(lseek(fd,base,SEEK_SET)!=(off_t)base || !full(p,8) || memcmp(p,"idx1",4)||u32(p+4)!=32*r.n)return false;
 unsigned pos=512;
 for(unsigned i=0;i<r.n;){
  unsigned count=r.n-i>1024?1024:r.n-i;
  if(!full(p,count*32))return false;
  for(unsigned j=0;j<count;j++,i++){
   uint8_t *v=p+j*32;
   unsigned bytes=u32(v+12);
   if(memcmp(v,r.old?"00db":"00dc",4)||memcmp(v+16,"01wb",4)||u32(v+8)!=pos-508
      ||u32(v+24)!=pos-500+bytes||u32(v+28)!=AUDIO||(!bytes && !i)
      ||(bytes && bytes!=(r.old?RGB:YUV)))return false;
   buf->offsets[i]=pos;pos+=bytes+MINIMUM;if(pos>base)return false;
   if(!bytes)++r.held;
  }
 }
 buf->offsets[r.n]=pos;return pos==base;
}
static inline unsigned saturate(int x){return (unsigned)x<32?(unsigned)x:x<0?0:31;}
static inline unsigned rgb(int y,int m,int n,int b){
 int yy=298*(y-16)+128;
 return 32768+saturate((yy+m)>>11)+(saturate((yy+n)>>11)<<5)+(saturate((yy+b)>>11)<<10);
}
static void pixels420(uint32_t *dst,const uint8_t *p){
 const uint8_t *u=p+36864,*v=u+9216;
 for(unsigned row=0;row<144;row+=2){
  for(unsigned i=0;i<256;i+=2){
   int a=*u++-128,b=*v++-128,m=409*b,n=-100*a-208*b,k=516*a;
   dst[i/2]=rgb(p[i],m,n,k)|(rgb(p[i+1],m,n,k)<<16);
   dst[i/2+128]=rgb(p[i+256],m,n,k)|(rgb(p[i+257],m,n,k)<<16);
  }
  p+=512;dst+=256;
 }
}
static void old_pixels(uint32_t *dst,const uint8_t *p){
 for(unsigned row=0;row<144;row++){
  const uint32_t *src=(const uint32_t *)(const void *)(p+(143-row)*512);
  for(unsigned j=0;j<128;j++){
   uint32_t a=src[j];
   *dst++=0x80008000u|(a&0x03e003e0u)|((a&0x001f001fu)<<10)|((a>>10)&0x001f001fu);
  }
 }
}
static bool packet(unsigned i,int audio,int video){
 uint8_t *p=buf->data;
 unsigned size=buf->offsets[i+1]-buf->offsets[i],bytes=size-MINIMUM;
 uint64_t t=stream_ticks();
 if(!full(p,size))return false;
 unsigned span=(unsigned)((stream_ticks()-t)*1000000/LIVE_TPS);
 if(span>r.ioMax)r.ioMax=span;
 ++reads;t=stream_ticks();
 if(memcmp(p,r.old?"00db":"00dc",4)||u32(p+4)!=bytes||memcmp(p+8+bytes,"01wb",4)
  ||u32(p+12+bytes)!=AUDIO||memcmp(p+16+bytes+AUDIO,"JUNK",4)||u32(p+20+bytes+AUDIO)!=488)return false;
 if(video>=0){
  if(bytes){
   writeImage=(writeImage+1)%FRAMES;
   if(r.old)old_pixels(buf->images[writeImage],p+8);
   else pixels420(buf->images[writeImage],p+8);
  }
  buf->ref[video]=writeImage;
  /* Optional padding from 1.23. Treat damaged or foreign fields as an
   * old clip. The reader never depends on a .txt sidecar or live guide. */
  TVText *c=buf->cue+video;
  const uint8_t *meta=p+24+bytes+AUDIO;
  memset(c,0,8);c->genre=12;c->minor=16;
  if(!memcmp(meta,"TV23",4)){
   unsigned n=meta[8];
   if(n<=90 && meta[9]<=30 && meta[10]<=30 && meta[11]<=30 &&
      n==(unsigned)meta[9]+meta[10]+meta[11] && meta[6]<=12 && meta[7]<=16){
    memcpy(c,meta+4,8+2*n);
    ++r.snapshots;
   }
  }
 }
 if(audio>=0){
  const uint32_t *src=(const uint32_t *)(const void *)(p+16+bytes);
  uint32_t *a=buf->left[audio],*b=buf->right[audio];
  for(unsigned j=0;j<NS/2;j++){
   unsigned l=src[2*j],h=src[2*j+1];
   a[j]=(l&65535u)|(h<<16);b[j]=(l>>16)|(h&0xffff0000u);
  }
  pcm_commit(a,NS*2);pcm_commit(b,NS*2);
 }
 span=(unsigned)((stream_ticks()-t)*1000000/LIVE_TPS);
 if(span>worstDecode)worstDecode=span;
 return true;
}
static bool refill(void){
 unsigned k=loaded++;
 if(k+origin>=r.n)return true;
 return packet(origin+k,(k+leadSlots)%CELLS,k%CELLS);
}
static void present(unsigned slot,bool reset){
 unsigned id=buf->ref[slot];
 const uint32_t *p=buf->images[id];
 const TVText *cue=buf->cue+slot;
 bool change=replay_room_frame(p,cue,r.ch,reset);
 if(cue->genre<12)++r.knownGenre;
 if(cue->count){
  ++r.ccFrames;
  if(change)++r.ccPages;
  if(r.ccOn)++r.ccShown;
 }
 if(reset || id!=lastImage || (r.ccOn && change)){replay_picture(p,r.ccOn);++draws;}
 else ++holds;
 lastImage=id;
}
static bool prime(unsigned pos){
 writeImage=FRAMES-1;
 origin=pos;limit=r.n+leadSlots-pos;retired=loaded=0;shown=~0u;
 memset(buf->left,0,sizeof(buf->left));memset(buf->right,0,sizeof(buf->right));
 pcm_commit(buf->left,sizeof(buf->left));pcm_commit(buf->right,sizeof(buf->right));
 /* Seeking to a held frame needs the preceding key picture. For an old
  * recording we also prime the earlier sound without modifying the file. */
 first=pos>leadSlots?pos-leadSlots:0;
 while(first && buf->offsets[first+1]-buf->offsets[first]==MINIMUM)--first;
 if(lseek(fd,buf->offsets[first],SEEK_SET)!=(off_t)buf->offsets[first])return false;
 for(unsigned k=first;k<pos;k++){
  int dest=k+leadSlots>=pos?(int)(k+leadSlots-pos):-1;
  if(!packet(k,dest,(int)((k+CELLS-pos)%CELLS)))return false;
 }
 while(loaded<PREP && loaded<limit)if(!refill())return false;
 return true;
}
static void clean(unsigned index){
 unsigned i=index%CELLS;
 memset(buf->left[i],0,NS*2);memset(buf->right[i],0,NS*2);
 pcm_commit(buf->left[i],NS*2);pcm_commit(buf->right[i],NS*2);
}
static void note(bool begin,int reason){
 if(!r.log && begin)r.log=new_log("RP",record);
 if(!r.log)return;
 FILE *f=fopen(record,"ab");if(!f){r.log=0;return;}
 if(begin)fprintf(f,"DSTV+ 1.24 REPLAY_OPEN file=R%06u.AVI format=%s ch=%u n=%u hold=%u delay_ms=%u extra=%u\n",
    r.num,r.old?"RGB555":"I420",r.ch,r.n,r.held,r.delay,leadSlots);
 else {
  fprintf(f,"REPLAY_TVYAN opens=%u scene_changes=%u word_hits=%u genre_lines=%u native_lines=%u snapshots=%u hold_reuse=%u frame_slots=%u buffer_bytes=%u\n",
      r.visits,r.scene,r.captions,r.genre,r.quotes,r.snapshots,holds,FRAMES,(unsigned)sizeof(Buffer));
  fprintf(f,"REPLAY_CC frames=%u pages=%u visible=%u toggles=%u enabled=%u genre_frames=%u match_pages=%u\n",
          r.ccFrames,r.ccPages,r.ccShown,r.ccSwitch,(unsigned)r.ccOn,r.knownGenre,r.matched);
  fprintf(f,"REPLAY_END result=%d pos=%u slots=%u rebuffer=%u skip=%u read_max_us=%u decode_max_us=%u reads=%u draws=%u pause=%u seek=%u\n",
    reason,r.position,r.n,r.restarts,r.skipped,r.ioMax,worstDecode,reads,draws,pauses,seeks);
 }
 if(fclose(f))r.log=0;
}
static unsigned level(void){return r.mute?0:r.gain*192;}
static int loop(void){
 unsigned last=~0u;
 uint64_t base=0;
 bool restart=true,draw=true;
 for(;;){
  if(restart){
   if(pcm_check())pcm_stop();
   r.loading=true;replay_screen(&r);
   if(!prime(r.position))return -3;
   present(0,true);shown=0;
   r.loading=false;replay_screen(&r);
   if(!r.pause){
    base=stream_ticks();
    if(pcm_long(buf->left[0],buf->right[0],CELLS*NS/2,level())!=PCM_MASK)return -4;
   }
   restart=false;draw=false;last=r.position;
  }
  unsigned key=replay_input();
  if(key==RB_BACK || key==RB_NEXT)return key;
  if(key==RB_PAUSE){r.pause=!r.pause;if(r.pause)++pauses;restart=true;continue;}
  if(key==RB_TOP || key==RB_REW || key==RB_FWD || key>=RB_SEEK){
   ++seeks;
   unsigned p=key==RB_TOP?0:key==RB_REW?(r.position>=149?r.position-149:0):
     key==RB_FWD?r.position+149:(key-RB_SEEK)*(r.n-1)/180;
   r.position=p>=r.n?r.n-1:p;restart=true;continue;
  }
  if(key==RB_CC){
   r.ccOn=!r.ccOn;++r.ccSwitch;
   replay_picture(buf->images[lastImage],r.ccOn);
   draw=true;
  }else if(key==RB_DRAW)draw=true;
  else if(key){
   if(key==RB_LOUD){if(r.gain<8)++r.gain;r.mute=false;}
   if(key==RB_SOFT && r.gain)--r.gain;
   if(key==RB_MUTE)r.mute=!r.mute;
   if(!r.pause)pcm_gain(level());
   draw=true;
  }
  if(!r.pause){
   unsigned i=(unsigned)((stream_ticks()-base)/PERIOD);
   if(i>=limit)return 0;
   if(i>=loaded){
    unsigned retry=origin+loaded;
    if(retry>=r.n)return 0;
    r.position=retry;++r.restarts;restart=true;continue;
   }
   while(retired+1<i)clean(retired++);
   if(i!=shown){
    if(i>shown+1)r.skipped+=i-shown-1;
    shown=i;
    if(i+origin<r.n){
     r.position=origin+i;
     present(i%CELLS,false);
    }
    if(r.position>=last+8)draw=true;
   }
  }
  if(draw){replay_screen(&r);last=r.position;draw=false;}
  if(!r.pause && loaded<limit && loaded<shown+AHEAD){
   if(!refill())return -3;
  }else replay_rest();
 }
}
int replay(unsigned num){
 r=(Replay){.num=num,.gain=3,.loading=true,.ccOn=true};
 Movie m;
 int result=-1;
 holds=seeks=pauses=reads=draws=worstDecode=0;leadSlots=0;pcm_boot();rec_release();
 r.log=new_log("RP",record);
 if(r.log){
  FILE *trace=fopen(record,"ab");
  if(trace){fprintf(trace,"DSTV+ 1.24 REPLAY_SELECT file=R%06u.AVI\n",num);fclose(trace);}
 }
 bool opened=false;
 if(!start_clock())result=-5;
 else if(open_movie(num,&m)){
  buf=malloc(sizeof(*buf));
  if(!buf)result=-2;
  else{
   leadSlots=r.old?OLD_WAIT:0;
   if(read_index()){
    note(true,0);opened=true;
    result=loop();
    if(pcm_check())pcm_stop();
    replay_room_end(&r);
   }
   free(buf);buf=NULL;
  }
 }
 if(fd>=0){close(fd);fd=-1;}
 if(!opened || !r.log)note(true,0);
 note(false,result);lastMovieLog=r.log;
 return result;
}
