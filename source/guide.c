/* UNSJ01: replies to 1405 contain one or more SI sections. Only read
 * EIT p/f, NIT and TOT already enabled by 1402. No FAT or waits here. */
#include "player.h"
#include "guide.h"
#include <string.h>
enum { EIT=64,NIT=4,TOT=32, SPACE=96+94*94, LIMIT=12288 };
static Station stations[63];
static unsigned keys[13]={0,27,26,0,25,24,22,23,21,16,0,0,0};
static unsigned serial,tod;
static uint64_t tick;
static bool enabled,regional;
static unsigned broadcast_day;
static struct {
 unsigned channel,state,kind,code,ack,size,remaining,got,valid,fail,negative,queries,peak;
 unsigned nit,eit,tot,emptyEit,pass,rearms,rearmAt,offAck,after,rejected,firstMs,eitReads;
 unsigned emptyRun,round,genreMs,retained,multi,genreReads,partials,liveResets;
 uint64_t started,retryAfter;
 bool stalled,fast,unsafe,noReset;
 uint64_t due[3],deadline,next;
 uint32_t packet[LIMIT/4];
} g;
/* Age the cached p/f pair with the receiver clock. Do not assign a
 * programme to a later time slot when the next event has not arrived. */
const Station *station(unsigned ch){
 Station *s=&stations[ch<=62?ch:0];
 Programme *a=s->programme;
 if(tick && (a[0].valid || a[1].valid)){
  uint64_t t=stream_ticks();
  if(t>=tick){
   unsigned sec=tod+(unsigned)((t-tick)/LIVE_TPS);
   for(unsigned j=0;j<2;j++)if(a[j].valid){
    int64_t delta=(int64_t)sec+((int)broadcast_day-(int)a[j].day)*86400LL-a[j].start;
    if(a[j].duration && delta>=(int)a[j].duration)a[j].valid=false;
    if(j && a[j].valid && !a[0].valid && delta>=0){a[0]=a[j];a[j].valid=false;++serial;}
   }
  }
 }
 return s;
}
void guide_clear_list(void){memset(stations,0,sizeof(stations));++serial;}
void guide_area(const unsigned char *channels){
 guide_clear_list();
 for(unsigned k=0;k<=12;k++)keys[k]=channels[k];
 regional=true;++serial;
}
unsigned guide_parts(unsigned ch){
 const Programme *p=station(ch)->programme;
 return (p[0].valid?1u:0u)|(p[1].valid?2u:0u);
}
bool guide_fault(void){return g.unsafe;}
bool guide_empty_confirmed(unsigned minimum){
 unsigned key=stations[g.channel].remote;
 return g.fast && !g.state && !g.fail && !g.unsafe && g.nit && !g.eit && !g.rejected &&
        g.emptyEit==g.eitReads && (g.pass==1 ||
        (g.pass==2 && !g.noReset && g.rearms && g.emptyEit>=g.rearmAt+3)) &&
        key && key<=12 && keys[key]==g.channel && g.emptyEit>=minimum;
}
/* A completely silent NIT is also possible on the retry (AV43, 22ch).
 * Only trim clean, explicitly empty EIT replies. Never trim an incomplete
 * p/f pair, parse failure, bad filter acknowledgement, or active request. */
bool guide_blank_limit(unsigned minimum){
 if(g.nit)return guide_empty_confirmed(minimum);
 return g.fast && !g.state && !g.fail && !g.unsafe && !g.stalled &&
        !g.rejected && !g.eit && !g.rearms && !g.noReset &&
        g.eitReads==g.emptyEit && g.emptyEit>=minimum;
}
void guide_sweep(unsigned ch,unsigned pass){
 guide_begin(ch);g.fast=true;g.pass=pass;
 uint64_t t=stream_ticks();
 g.due[0]=t+LIVE_TPS/2;
 g.due[1]=t+LIVE_TPS/8;
 g.due[2]=t+LIVE_TPS/3;
}
unsigned key_to_channel(unsigned k){return k<=12?keys[k]:0;}
void set_preset(unsigned k,unsigned ch){
 if(!k || k>12 || ch<13 || ch>62)return;
 for(unsigned i=1;i<=12;i++)if(keys[i]==ch)keys[i]=keys[k];
 keys[k]=ch;++serial;
}
void remember_channel(unsigned ch){
 for(unsigned i=1;i<=12;i++)if(keys[i]==ch)return;
 for(unsigned i=1;i<=12;i++)if(!keys[i]){set_preset(i,ch);return;}
}
unsigned guide_revision(void){return serial;}
void guide_enable(bool on){enabled=on;guide_refresh();}
bool guide_enabled(void){return enabled;}
void guide_refresh(void){g.due[0]=0;++serial;}
void guide_begin(unsigned ch){
 memset(&g,0,sizeof(g));g.channel=ch;
 remember_channel(ch);
 uint64_t t=stream_ticks();
 g.started=t;
 g.due[0]=t+LIVE_TPS*3u/4;g.due[1]=t+LIVE_TPS;g.due[2]=t+LIVE_TPS*3u/2;
}
static unsigned be(const uint8_t *p){return p[0]*256+p[1];}
static unsigned bcd(unsigned a){return (a&15)>9 || (a>>4)>9?100:(a>>4)*10+(a&15);}
static unsigned hms(const uint8_t *p){
 unsigned h=bcd(*p),m=bcd(p[1]),s=bcd(p[2]);
 return h>=100||m>=60||s>=60?~0u:h*3600+m*60+s;
}
/* Japanese TOT and the DS RTC are both wall times here. The MJD of
 * 1970-01-01 is 40587. Do not apply a second timezone adjustment. */
int64_t guide_wall(void){
 uint64_t now=stream_ticks();
 if(!tick || now<tick || broadcast_day<40587 || tod>=86400)return 0;
 return (int64_t)(broadcast_day-40587)*86400+tod+(int64_t)((now-tick)/LIVE_TPS);
}
bool guide_clock(unsigned *h,unsigned *m,unsigned *d){
 int64_t stamp=guide_wall();
 if(!stamp)return false;
 unsigned t=(unsigned)(stamp%86400);
 *d=(unsigned)((stamp/86400+4)%7);*h=t/3600;*m=(t/60)%60;return true;
}
static unsigned jis(unsigned a,unsigned b){
 if(a<33 || b<33 || a>126 || b>126)return 31;
 if(a==0x7a){
  switch(b){
    case 0x54:return 1638;case 0x56:return 2629;case 0x57:return 3151;
    case 0x58:return 510;case 0x5a:return 3656;case 0x5b:return 3228;
    case 0x5c:return 1775;case 0x66:return 2483;case 0x6a:return 2938;
    case 0x6b:return 2737;case 0x6c:return 3033;
  }
  return 31;
 }
 return 96+(a-33)*94+b-33;
}
/* ARIB STD-B24 default SI sets. Bound every designation and shift.
 * Preserve printable characters even if a private symbol is unknown. */
static void text24(uint16_t *out,unsigned cap,const uint8_t *p,unsigned n){
 unsigned group[4]={0x42,0x4a,0x30,0x31},gl=0,gr=2,ss=4,z=0;
 for(unsigned i=0;i<n && z+1<cap;){
  unsigned c=p[i++];
  if(c==0x1b && i<n){
   unsigned x=p[i++];
   if(x==0x6e || x==0x6f){gl=x-0x6c;continue;}
   if(x>=0x7c && x<=0x7e){gr=0x7f-x;continue;}
   if(x==36 && i<n)x=p[i++];
   if(x>=40 && x<44 && i<n){
    if(p[i]==32 && i+1<n)++i;
    group[x-40]=p[i++];
   }else if(x>=48)group[0]=x;
   continue;
  }
  if(c==14 || c==15){gl=c==14;continue;}
  if(c==25 || c==29){ss=c==25?2:3;continue;}
  if(c==32 || c==0xa0 || c==13){out[z++]=0;continue;}
  if(c==0x9b){while(i<n && p[i++]<64){}continue;}
  if(c==0x8b || c==0x90 || c==0x91 || c==0x93 || c==0x94){if(i<n)++i;continue;}
  if(c<33 || (c>=127 && c<=0xa0) || c==255)continue;
  unsigned t=group[ss!=4?ss:c>=128?gr:gl];ss=4;
  unsigned a=c&127,v=31;
  if(t==0x4a || t==0x36)v=a-32;
  else if(t==0x30 || t==0x37 || t==0x31 || t==0x38){
   bool hira=t==0x30 || t==0x37;
   static const unsigned end[6]={0x3c,0x23,0x56,0x57,0x22,0x26};
   if(a>=0x79)v=jis(0x21,end[a-0x79]);
   else if(a==0x77 || a==0x78)v=jis(0x21,(hira?0x35:0x33)+(a-0x77));
   else v=jis(hira?0x24:0x25,a);
  }else if(i<n && (t==0x42 || t==0x39 || t==0x3a || t==0x3b)){
   unsigned b=p[i++]&127;
   v=jis(a,b);
  }
  out[z++]=v<SPACE?v:31;
 }
 out[z]=0xffff;
}
static bool event(Station *s,const uint8_t *p,unsigned len){
 if(len<18 || !(p[5]&1) || p[6]>1)return false;
 unsigned end=len-4,idx=p[6];
 if(end<26)return false;
 Programme e={.day=be(p+16),.start=hms(p+18),.duration=hms(p+21),.id=be(p+14),.genre=12};
 e.title[0]=e.detail[0]=65535;
 if(e.start>=86400 || e.duration==~0u)return false;
 unsigned stop=26+(be(p+24)&4095);
 if(stop>end)return false;
 for(unsigned i=26;i+2<=stop;){
  unsigned id=p[i],n=p[i+1];i+=2;
  if(n>stop-i)return false;
  const uint8_t *q=p+i;i+=n;
  if(id==0x4d && n>=5 && q[3]<=n-5){
   unsigned l=q[3],b=q[4+l];if(b>n-5-l)return false;
   if(!e.valid || !memcmp(q,"jpn",3)){
    text24(e.title,71,q+4,l);text24(e.detail,186,q+5+l,b);
    e.valid=e.title[0]!=65535;
   }
  }
  if(id==0x54 && n>=2 && !(n&1) && e.genre==12){
   /* A descriptor can have several entries, including extension
    * categories. Keep the first usable main/sub pair in wire order. */
   for(unsigned j=0;j<n;j+=2)if((q[j]>>4)<12){
    e.genre=q[j]>>4;e.subPlusOne=(q[j]&15)+1;
    if(j)++g.multi;
    break;
   }
  }
 }
 /* Merge only a repeated identity at exactly the same station and time,
  * including a programme just promoted from the following slot. */
 if(s->tsid==be(p+8)){
  for(unsigned j=0;j<2;j++){
   const Programme *old=s->programme+j;
   if(!old->valid || old->id!=e.id || old->day!=e.day || old->start!=e.start)continue;
   if(!e.valid && e.genre<12){
    memcpy(e.title,old->title,sizeof(e.title));memcpy(e.detail,old->detail,sizeof(e.detail));
    e.valid=true;
   }
   if(e.valid && e.genre==12 && old->genre<12){
    e.genre=old->genre;e.subPlusOne=old->subPlusOne;++g.retained;
   }
   break;
  }
 }
 if(!e.valid)return false;
 /* Do not lose a following event received before the present event.
  * Conversely, do not combine two transport streams or overlapping slots. */
 if(s->tsid && s->tsid!=be(p+8)){
  s->programme[0].valid=s->programme[1].valid=false;
 }
 if(idx==0 && s->programme[1].valid && e.duration){
  int64_t gap=((int)s->programme[1].day-(int)e.day)*86400LL+s->programme[1].start-e.start;
  if(gap<(int64_t)e.duration)s->programme[1].valid=false;
 }
 s->programme[idx]=e;s->tsid=be(p+8);s->received=stream_ticks();
 ++g.eit;return true;
}
static bool network(Station *s,const uint8_t *p,unsigned len){
 if(len<16 || !(p[5]&1))return false;
 unsigned stop=len-4,pos=10+(be(p+8)&4095);
 if(pos+2>stop)return false;
 unsigned end=pos+2+(be(p+pos)&4095);pos+=2;
 if(end>stop)return false;
 while(pos+6<=end){
  unsigned ts=be(p+pos),limit=pos+6+(be(p+pos+4)&4095);pos+=6;
  if(limit>end)return false;
  if(s->tsid && s->tsid!=ts){pos=limit;continue;}
  if(!s->tsid && limit!=end)return false;
  while(pos+2<=limit){
   unsigned id=p[pos],n=p[pos+1];pos+=2;
   if(pos+n>limit)return false;
   if(id==0xcd && n>=2 && (p[pos+1]>>2)<=n-2){
    unsigned k=p[pos];
    if(k && k<=12){s->remote=k;if(!regional)set_preset(k,g.channel);}
    text24(s->name,18,p+pos+2,p[pos+1]>>2);
    ++g.nit;return true;
   }
   pos+=n;
  }
  pos=limit;
 }
 return false;
}
static bool parse(const uint8_t *p,unsigned n){
 bool valid=false;
 Station *s=stations+g.channel;
 while(n>=3){
  unsigned len=3+(be(p+1)&4095);
  if(len>n || len<8)break;
  if(*p==0x4e && g.kind==EIT)valid|=event(s,p,len);
  if(*p==0x40 && g.kind==NIT)valid|=network(s,p,len);
  if(*p==0x73 && g.kind==TOT && len>=14 && hms(p+5)<86400){
   broadcast_day=be(p+3);tod=hms(p+5);tick=stream_ticks();valid=true;++g.tot;
  }
  p+=len;n-=len;
 }
 if(valid)++serial;
 return valid;
}
bool guide_busy(void){return g.state!=0;}
static void suspend(unsigned err){
 unsigned state=g.state;
 g.state=0;g.stalled=true;g.unsafe=true;++g.fail;
 log_event("EPG_PAUSE ch=%u mask=%u code=%04X reason=%u remaining=%u state=%u",g.channel,g.kind,g.code,err,g.remaining,state);
}
static unsigned title_len(const Programme *p){
 unsigned n=0;
 if(p->valid)while(n<70 && p->title[n]!=65535)++n;
 return n;
}
static void done(uint64_t t){
 bool valid=false,empty=false;
 if(g.kind==EIT)++g.eitReads;
 if(g.code==0x0534 && g.size<=LIMIT && g.ack==g.kind){
  valid=parse((const uint8_t*)g.packet,g.size);
  if(valid){
   ++g.valid;
   if(g.kind==EIT){
    if(!g.firstMs)g.firstMs=(unsigned)((t-g.started)*1000u/LIVE_TPS);
    if(g.rearms)++g.after;
   }
   if(g.kind==EIT && (g.eit<=4 || g.fast)){
    const Programme *p=station(g.channel)->programme;
    log_event("EPG_DATA ch=%u parts=%u now=%u from=%u chars=%u next=%u next_from=%u next_chars=%u genre=%u minor=%u",g.channel,guide_parts(g.channel),
       p[0].id,p[0].start,title_len(p),p[1].id,p[1].start,title_len(p+1),p->valid?p->genre:12,p->valid && p->subPlusOne?p->subPlusOne-1:16);
   }
  }else if(g.kind==EIT){
   /* A complete, but unusable, p/f reply must not disable time and
    * network updates. Back off on repeated content failures. */
   ++g.rejected;
   if(g.rejected<=2)log_event("EPG_REJECT ch=%u len=%u first=%02X",g.channel,g.size,g.size?*(uint8_t*)g.packet:0);
  }else ++g.fail;
 }else if(g.code==0x0544){
  ++g.negative;
  if(g.kind==EIT && g.ack==EIT && g.size==1 && *(const uint8_t*)g.packet==3){++g.emptyEit;empty=true;}
 }
 else ++g.fail;
 if(g.kind==EIT){
  g.emptyRun=empty?g.emptyRun+1:0;
  const Programme *now=station(g.channel)->programme;
  if(valid && now->valid && now->genre<12){
   ++g.genreReads;
   if(!g.genreMs)g.genreMs=(unsigned)((t-g.started)*1000/LIVE_TPS);
   g.round=g.partials=0;
  }else if(valid)++g.partials;
 }
 if(g.queries<=6 || valid || (!valid && g.fail && g.fail<=3))
  log_event("EPG_REPLY ch=%u mask=%u code=%04X ack=%02X len=%u first=%02X parsed=%u",
   g.channel,g.kind,g.code,g.ack,g.size,g.size?*(uint8_t*)g.packet:0,valid);
 unsigned j=g.kind==EIT?0:g.kind==NIT?1:2;
 g.due[j]=t+LIVE_TPS*(valid?(j==0?18:120):(j==0?4:12));
 if(g.fast){
  if(!j)g.due[0]=t+LIVE_TPS*(g.eitReads&1?5:7)/10;
  else if(!valid)g.due[j]=t+LIVE_TPS*(j==1?2:3);
 }
 if(!g.fast && j && !valid && g.queries<12)g.due[j]=t+LIVE_TPS*2;
 if(!g.fast && !j){
  if(valid && guide_parts(g.channel)!=3)g.due[0]=t+LIVE_TPS*2u;
  if(valid && g.partials)g.due[0]=t+LIVE_TPS*(g.partials<=4?2u:10u);
  if(empty && g.emptyRun<12 && !g.rejected)
   g.due[0]=t+LIVE_TPS*(g.eitReads&1?7u:11u)/10;
  if(!valid && g.rejected>=3)g.due[0]=t+LIVE_TPS*12u;
 }
 g.next=t+LIVE_TPS/8;g.state=0;
 if(g.fail>=4)g.stalled=true;
}
/* A 0544/03 reply means the receiver has no section ready. Repeating
 * the same read indefinitely did not help on some stations. On a retry
 * sweep or after consecutive confirmed empty live replies, give the SI
 * filter one fresh start using the two masks supported by UNSJ01.
 * No retune, no audio/video reset. A live recording needs queue headroom.
 * Hold ownership of the shared FIFO through both fixed-size replies. */
static bool should_rearm(uint64_t t){
 if(g.fail || g.unsafe || !g.nit || g.noReset)return false;
 if(g.fast)return g.pass==2 && !g.eit && !g.rearms && !guide_parts(g.channel) && g.emptyEit>=2;
 /* Require four consecutive confirmed empty replies, both other SI
  * tables and a safe disk window. Never toggle on generic I/O errors. */
 if(!g.tot || g.emptyRun<4 || t<g.retryAfter || g.round>=2 || g.rearms>=8)return false;
 const Programme *now=station(g.channel)->programme;
 if(now->valid && now->genre<12)return false;
 return rec_filter_window();
}
static void rearm_step(uint64_t t){
 uint32_t n,head,ack;
 if(g.state==4){
  if(!cc_count(&n) || n || !guide_filter(true)){suspend(10);return;}
  g.state=5;g.next=t+LIVE_TPS/1000;
  return;
 }
 if(!cc_count(&n) || n>8){suspend(11);return;}
 if(n<8){g.next=t+LIVE_TPS/1000;return;}
 if(!cc_read(&head,true) || !cc_read(&ack,true)){suspend(12);return;}
 unsigned expected=g.state==3?0x25:0x65;
 bool ok=head==0x06000224 && (ack&255)==expected;
 if(g.state==3){
  g.offAck=ok;
  /* Even a rejected selection must be followed by the normal mask. */
  g.state=4;g.next=t+LIVE_TPS/64;
 }else{
  g.state=0;g.next=t+LIVE_TPS/8;g.due[0]=t+LIVE_TPS/2;
  log_event("EPG_REARM ch=%u pass=%u attempt=%u empty=%u off=%u on=%u head=%08lX ack=%02X",
   g.channel,g.pass,g.rearms,g.emptyEit,g.offAck,ok,(unsigned long)head,(unsigned)ack&255);
  if(!ok || !g.offAck)g.noReset=true;
 }
}
static void poll(uint64_t t,bool permit){
 uint32_t n,v;
 if(!g.state){
  if(!enabled || g.stalled || !permit || t<g.next)return;
  if(should_rearm(t)){
   if(!cc_count(&n) || n || !guide_filter(false)){suspend(9);return;}
   if(!g.fast){
    g.emptyRun=0;++g.round;g.retryAfter=t+LIVE_TPS*12u;
    if(rec_capturing())++g.liveResets;
   }
   g.rearmAt=g.emptyEit;++g.rearms;g.state=3;g.deadline=t+LIVE_TPS/4;g.next=t+LIVE_TPS/1000;
   return;
  }
  unsigned j=0;while(j<3 && t<g.due[j])++j;
  if(j==3)return;
  g.kind=j==0?EIT:j==1?NIT:TOT;
  if(!cc_count(&n) || n || !guide_query(g.kind)){suspend(1);return;}
  ++g.queries;g.state=1;g.deadline=t+LIVE_TPS*2u;g.next=t+LIVE_TPS/1000;
  return;
 }
 if(t>=g.deadline){suspend(2);return;}
 if(t<g.next)return;
 if(g.state>=3){rearm_step(t);return;}
 if(!cc_count(&n) || n>16384){suspend(3);return;}
 if(g.state==1){
  if(n<5){g.next=t+LIVE_TPS/1000;return;}
  if(!cc_read(&v,true)){suspend(4);return;}
  g.code=v&65535;
  unsigned total=(v>>24)|((v>>8)&0xff00);
  if(total<5 || total>LIMIT+5 || !cc_read(&v,false)){suspend(5);return;}
  g.size=total-5;g.remaining=((total+3)&~3u)-5;g.got=0;g.ack=v&255;g.state=2;
  if(!g.remaining)done(t);
  return;
 }
 for(unsigned i=0;i<24 && g.remaining;i++){
  bool word=g.code==0x0534 && g.got+4<=g.size;
  unsigned take=word?4:1;if(n<take)break;
  if(!cc_read(&v,word)){suspend(6);return;}
  if(g.got<g.size){
   if(word)g.packet[g.got/4]=v;
   else ((uint8_t*)g.packet)[g.got]=(uint8_t)v;
  }
  n-=take;g.got+=take;g.remaining-=take;
  if((i&3)==3 && stream_ticks()-t>LIVE_TPS/1600)break;
 }
 if(!g.remaining)done(t);
 else if(!n)g.next=t+LIVE_TPS/1000;
}
void guide_service(bool permit){
 if(!g.state && (!permit || !enabled || g.stalled))return;
 uint64_t now=stream_ticks();poll(now,permit);
 unsigned cost=(unsigned)(stream_ticks()-now);if(cost>g.peak)g.peak=cost;
}
void guide_end(void){
 if(!enabled && !g.queries)return;
 const Programme *p=station(g.channel)->programme;
 log_event("EPG_GENRE ch=%u pass=%u current=%u minor=%u next=%u first_ms=%u hits=%u kept=%u multi=%u rec_rearms=%u",
  g.channel,g.pass,p->valid?p->genre:12,p->valid && p->subPlusOne?p->subPlusOne-1:16,
  p[1].valid?p[1].genre:12,g.genreMs,g.genreReads,g.retained,g.multi,g.liveResets);
 log_event("EPG_QUALITY ch=%u pass=%u reads=%u empty03=%u rejected=%u rearmed=%u after=%u first_ms=%u parts=%u",
  g.channel,g.pass,g.eitReads,g.emptyEit,g.rejected,g.rearms,g.after,g.firstMs,guide_parts(g.channel));
 log_event("EPG_END ch=%u queries=%u ok=%u empty=%u failed=%u eit=%u nit=%u tot=%u key=%u state=%u suspended=%u max_us=%u",
  g.channel,g.queries,g.valid,g.negative,g.fail,g.eit,g.nit,g.tot,stations[g.channel].remote,g.state,g.stalled,
  (unsigned)((uint64_t)g.peak*1000000/LIVE_TPS));
}

/* A small snapshot of the receiver's p/f pairs. Time differences use
 * the RTC, not its timezone. A backwards RTC or a superseded slot
 * invalidates the entry. Only touch FAT outside the A/V loop. */
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <errno.h>
#define EPG_PATH LOGDIR "/EPG113.DAT"
typedef struct {
 uint8_t magic[8];
 int64_t rtc;
 uint32_t day,second,region,checksum;
 struct {uint32_t ch;Station st;} rows[12];
} Cache;
static const unsigned char magic[8]={'D','S','P','F','1','1','3',1};
static uint32_t sum_cache(Cache *c){
 c->checksum=0;uint32_t x=0x13579u;
 const uint8_t *p=(const uint8_t *)c;
 for(unsigned j=0;j<sizeof(*c);j++)x=(x<<5)+x+p[j];
 return x;
}
static bool useful(const Programme *p,int64_t current){
 int64_t dt=current-((int64_t)p->day*86400+p->start);
 return p->valid && p->title[0]!=65535 && p->genre<=12 &&
        p->duration>0 && p->duration<=86400 && p->start<86400 &&
        dt < p->duration && dt>=-86400;
}
static bool clean_text(Programme *p){
 for(unsigned j=0;j<2;j++){
  unsigned cap=j?186:71,n=0;
  uint16_t *q=j?p->detail:p->title;
  for(;n<cap && q[n]!=65535;n++)if(q[n]>=SPACE)return false;
  if(n>=cap)return false;
 }
 return true;
}
unsigned guide_recall(unsigned region){
 FILE *f=fopen(EPG_PATH,"rb");if(!f)return 0;
 Cache *c=malloc(sizeof(Cache));
 bool ok=c && fread(c,1,sizeof(Cache),f)==sizeof(Cache) && fgetc(f)==EOF;
 fclose(f);
 unsigned n=0;
 if(!ok || memcmp(c->magic,magic,8) || c->region!=region || !c->day ||
    c->day>65535 || c->second>=86400 || c->rtc<=0)goto out;
 uint32_t sum=c->checksum;if(sum_cache(c)!=sum)goto out;
 int64_t now=(int64_t)time(NULL);
 if(now<c->rtc || now-c->rtc>86400)goto out;
 int64_t current=(int64_t)c->day*86400+c->second+now-c->rtc;
 for(unsigned i=0;i<12;i++){
  unsigned ch=c->rows[i].ch;
  if(ch<13 || ch>62 || keys[i+1]!=ch)continue;
  Station *s=&c->rows[i].st;
  for(unsigned j=0;j<2;j++)if(s->programme[j].subPlusOne>16)s->programme[j].subPlusOne=0;
  Programme *p=s->programme;
  for(unsigned j=0;j<2;j++)p[j].valid=useful(p+j,current)&&clean_text(p+j);
  if(!p[0].valid && p[1].valid && (int64_t)p[1].day*86400+p[1].start<=current){
   p[0]=p[1];p[1].valid=false;
  }
  if(!p[0].valid && !p[1].valid)continue;
  s->name[17]=65535;
  for(unsigned j=0;j<17 && s->name[j]!=65535;j++)if(s->name[j]>=SPACE)s->name[j]=65535;
  s->received=0;
  stations[ch]=*s;++n;
 }
 if(n){
  broadcast_day=(unsigned)(current/86400);
  tod=(unsigned)(current%86400);tick=stream_ticks();++serial;
 }
out:
 free(c);return n;
}
int guide_store(unsigned region){
 if(!tick || !broadcast_day || stream_ticks()<tick)return 0;
 int64_t now=(int64_t)time(NULL);if(now<=0)return 0;
 uint64_t t=stream_ticks();
 unsigned sec=tod+(unsigned)((t-tick)/LIVE_TPS);
 int64_t current=(int64_t)broadcast_day*86400+sec;
 Cache *c=calloc(1,sizeof(Cache));if(!c)return -1;
 memcpy(c->magic,magic,8);
 c->region=region;c->day=broadcast_day+sec/86400;c->second=sec%86400;c->rtc=now;
 int count=0;
 for(unsigned j=0;j<12;j++){
  unsigned ch=keys[j+1];
  if(ch<13 || ch>62)continue;
  const Station *s=station(ch);
  if(!useful(s->programme,current) && !useful(s->programme+1,current))continue;
  c->rows[j].ch=ch;c->rows[j].st=*s;++count;
 }
 if(count){
  c->checksum=sum_cache(c);
  FILE *f=fopen(EPG_PATH,"rb");
  if(f){
   unsigned char header[8];
   bool ours=fread(header,1,8,f)==8 && !memcmp(header,magic,8);
   fclose(f);if(!ours){free(c);return -1;}
  }else if(errno!=ENOENT){free(c);return -1;}
  f=fopen(EPG_PATH,"wb");
  if(!f)count=-1;
  else{
   bool ok=fwrite(c,1,sizeof(Cache),f)==sizeof(Cache);
   if(fclose(f)!=0 || !ok)count=-1;
  }
 }
 free(c);return count;
}
