#include <nds.h>
#include <sys/stat.h>
#include <fat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "player.h"
#include "schedule.h"
#include "ui.h"

_Static_assert(NUM_STATES==NUM_PHASES,"state labels");
#include "cardpack.h"
#include "cardpack.inc"
#include <time.h>
#include "replay.h"

static uint16_t *top,*bottom;
static uint16_t pixels[256*192] __attribute__((aligned(32)));
enum { BLACK=0x8000, WHITE=0xffff, INK=0xbce5, GRAY=0xc631, MINT=0xdfc3,
       GREEN=0x9da1, ORANGE=0x833f, RED=0x98bb, YELLOW=0x83ff };
enum { DIAL_PAGE, INFO_PAGE, GRID_PAGE, SET_PAGE, TOOLS_PAGE, ASSIGN_PAGE, GAMES_PAGE, CONFIG_PAGE, DESIGN_PAGE, PICTURE_PAGE, SOUND_PAGE, BOOK_PAGE, NOTE_PAGE, TRIP_PAGE, REST_PAGE, FRIEND_PAGE, GUIDESET_PAGE };
static unsigned page,selected=21,target,revision,guideLine,rows,offset,assignKey,assignCh;
static bool soundEffects=true,askReplay,autosearch,live,viewing,detailMode;
static unsigned announced,browseCh;
static bool peekNext,askWalk;
static uint64_t reserveUntil;
static const char *reserveNote;
static void reserve_begin(void);
static void reserve_draw(void);
static void reserve_reset(void);
static bool timer_button(unsigned x,unsigned y){
 return (x<63 && y<16) || (x>=198 && y>=118 && y<143);
}
static unsigned chosen(unsigned ch);
static void fillbox(int x,int y,int w,int h,unsigned col){
 if(x<0 || x+w>256 || y<0 || y+h>192)return;
 for(int j=0;j<h;j++)for(int i=0;i<w;i++)pixels[(y+j)*256+x+i]=col;
}
static void blit(unsigned base,int w,int h,int x,int y){
 const uint16_t *src=_binary_ui_bin_start+base;
 uint16_t *dest=pixels+y*256+x;
 int remaining=w*h;
 while(remaining>0){
  unsigned v=*src++,n=1;
  if(!v){n=*src++;v=*src++;}
  remaining-=(int)n;
  do{*dest++=v;}while(--n);
 }
}
static void sprite(unsigned base,int w,int h,int x,int y){
 const uint16_t *src=_binary_ui_bin_start+base;
 for(int j=0;j<h;j++)for(int i=0;i<w;i++){
  unsigned c=*src++;
  if(c && (unsigned)(y+j)<192 && (unsigned)(x+i)<256)pixels[(y+j)*256+x+i]=c;
 }
}
static unsigned glyph(const char **s){
 const uint8_t *p=(const uint8_t*)*s;
 unsigned v=*p++;
 if(v<128){*s=(const char*)p;return v<32?0:v-32;}
 if(v>=224 && *p && p[1]){v=((v&15)<<12)|((p[0]&63)<<6)|(p[1]&63);p+=2;}
 else if(*p){v=((v&31)<<6)|(*p++&63);}
 *s=(const char*)p;
 unsigned lo=0,hi=sizeof(map)/sizeof(map[0]);
 while(lo<hi){
  unsigned m=(lo+hi)/2;if(map[m].ch==v)return map[m].idx;
  if(map[m].ch<v)lo=m+1;else hi=m;
 }
 return 31;
}
static int letter(int x,int y,unsigned id,unsigned color){
 unsigned width=id<96?6:12;
 if(id>=96+94*94 || x<0 || x+(int)width>256 || y<0 || y>181)return x+width;
 const uint16_t *f=_binary_ui_bin_start+FACE+id*11;
 for(int j=0;j<11;j++){
  unsigned bits=f[j];
  for(unsigned i=0;i<width;i++)if(bits&(2048>>i))pixels[(y+j)*256+x+i]=color;
 }
 return x+width;
}
static void txt(int x,int y,unsigned color,const char *s){
 while(*s && x<256)x=letter(x,y,glyph(&s),color);
}
static void mid(int x,int y,unsigned color,const char *s){
 int w=0;const char *p=s;
 while(*p)w+=glyph(&p)<96?6:12;
 txt(x-w/2,y,color,s);
}
static void field(int x,int y,int w,unsigned color,const uint16_t *s){
 int end=x+w;
 for(unsigned i=0;i<70 && s[i]!=65535 && x+(s[i]<96?6:12)<=end;i++)
  x=letter(x,y,s[i],color);
}
#include "atlas.inc"
static void publish(uint16_t *to){
 DC_FlushRange(pixels,sizeof(pixels));
 dmaCopy(pixels,to,sizeof(pixels));
}
static volatile unsigned currentPage,flipPending;
static volatile unsigned vblanks,flips,lastFlip,maxInterval,fallbacks;
static void page_flip(void) {
    if(flipPending) {
        unsigned distance=vblanks-lastFlip;
        if(flips && distance>maxInterval)maxInterval=distance;
        ++flips;
        lastFlip=vblanks;
        currentPage^=1;
        REG_BG3CNT=(REG_BG3CNT&~BG_MAP_BASE(31))|BG_MAP_BASE(currentPage*8);
        flipPending=0;
    }
}
static void display_interrupt(void) {
    ++vblanks;
    page_flip();
}
void screen_stats(unsigned *shown,unsigned *maxV,unsigned *fallback) {
    IrqState key=irqLock();
    *shown=flips;
    *maxV=maxInterval;
    *fallback=fallbacks;
    irqUnlock(key);
}
static void menu_page(void) {
    flipPending=0;
    currentPage=0;
    flips=maxInterval=fallbacks=0;
    REG_BG3CNT&=~BG_MAP_BASE(31);
}
static void badge(unsigned ch);
static void keep_caption(const uint32_t *p);
static uint16_t littleTV[18][32];
static unsigned sceneChanges;
/* A frame pointer is borrowed only while replay owns the frame pool.
 * Never consult live captions or current guide data for a recording. */
static const uint32_t *clipFrame;
static TVText clipText;
static unsigned clipRev,clipChannel,visits,sceneBase,wordBase,genreBase,lineBase;
static unsigned returnRoom;
static bool clipPaused;
static unsigned clipSeconds;
static void yan_picture(const uint16_t *src){
 // Sample only the active image. Motion feedback is silent and rate limited.
 unsigned changes=0;
 for(int y=0;y<18;y++)for(int x=0;x<32;x++){
  unsigned c=0x8000|src[(4+y*8)*256+4+x*8];
  if(!((x|y)&1)){
   int diff=(int)((littleTV[y][x]>>5)&31)-(int)((c>>5)&31);
   changes+=diff>7 || diff< -7;
  }
  littleTV[y][x]=c;
 }
 if(changes>62)sceneChanges++;
}
void stream_picture(const uint32_t *p) {
    if(page==FRIEND_PAGE)yan_picture((const uint16_t*)p+24*256);
    keep_caption(p);
    if(page==NOTE_PAGE && noteFreeze)return;
    /* Use separate 128 KiB VRAM pages. A finished page becomes visible
     * on the next VBlank. No blocking wait in the PCM refill loop. */
    IrqState irq=irqLock();
    if(flipPending){++fallbacks;page_flip();}
    irqUnlock(irq);
    volatile uint32_t *to=(volatile uint32_t *)(top+(currentPage^1)*65536);
    if(enlarge || intensity || brightness!=2)display_style(to,p);
    else for(unsigned i=0;i<256*192/2;i+=4) {
        to[i]=p[i]|0x80008000u;
        to[i+1]=p[i+1]|0x80008000u;
        to[i+2]=p[i+2]|0x80008000u;
        to[i+3]=p[i+3]|0x80008000u;
    }
    if(cc_position()==CC_TOP && cc_rows()) {
        unsigned n=cc_rows()*128;
        const uint32_t *strip=cc_pixels();
        to+=256*192/2-n;
        for(unsigned i=0;i<n;i++)to[i]=strip[i];
    }
    if(announced<45 && chosen(target)){
        ++announced;
        badge(target);
        int inset=announced<6?(6-announced)*10:announced>39?(announced-39)*10:0;
        volatile uint16_t *line=top+(currentPage^1)*65536+192+inset;
        for(int y=0;y<24;y++)for(int x=0;x<64-inset;x++)line[y*256+x]=pixels[y*256+x];
    }
    flipPending=1;
}
static void header(const char *title);
#include "toy.inc"
static const char *area_name(unsigned ch);
static void short_name(int x,int y,int width,unsigned col,const char *name);
static void clock_face(void){
 unsigned h,m,d;
 if(!guide_clock(&h,&m,&d)){
  time_t t=time(NULL);struct tm value;
  if(!localtime_r(&t,&value)){txt(4,2,WHITE,"--:--");return;}
  h=value.tm_hour;m=value.tm_min;d=value.tm_wday;
 }
 dusk=h>=17 || h<6;
 unsigned z[4]={h/10,h%10,m/10,m%10};
 for(unsigned i=0;i<4;i++)centre_skin(SK_CLOCK+z[i],8+i*8+(i>1?5:0),8);
 unsigned t=(unsigned)(stream_ticks()/(LIVE_TPS/60))%60;
 centre_skin(SK_COLON+(t<30?0:t<35 || t>=55?1:2),22,8);
 centre_skin(SK_WEEK+(d%7),53,8);
}
static unsigned chosen(unsigned ch){
 for(unsigned k=1;k<=12;k++)if(key_to_channel(k)==ch)return k;
 return 0;
}
static void number(int x,int y,unsigned key){
 if(!key || key>12)return;
 centre_skin(SK_NUM+key-1,x+23,y+8);
}
static void header(const char *title){
 clock_face();mid(130,2,WHITE,title);
}
static void bar(unsigned ch,const LiveView *v){
 char s[48];RecView q=rec_view();
 if(!v){snprintf(s,sizeof(s),"Ａ %02uch  Ｘ 検索",ch);header(s);return;}
 clock_face();
 if(reserveNote && stream_ticks()<reserveUntil){
  mid(129,2,YELLOW,reserveNote);return;
 }
 if(v->syncPanel){
  if(v->syncPanel==1)snprintf(s,sizeof(s),"音声  %4u ms",avsync_ms());
  else snprintf(s,sizeof(s),"%s",v->syncPanel==2?"録画中は変更不可":"メモリ不足");
 }else if(q.state==REC_ACTIVE || q.state==REC_STARTING){
  snprintf(s,sizeof(s),timer_active()?"予約録画 %02u:%02u %02uch":"録画  %02u:%02u  %02uch",q.seconds/60,q.seconds%60,ch);
 }else if(q.state==REC_SAVING)strcpy(s,"録画を保存中");
 else if(q.state==REC_SAVED)snprintf(s,sizeof(s),"保存  R%06u",q.number);
 else if(q.state==REC_FULL)strcpy(s,"空き容量不足");
 else if(q.state==REC_SLOW)strcpy(s,"書込遅延で録画停止");
 else if(q.state>REC_SAVED)strcpy(s,"録画できません");
 else if(timer_waiting(ch)){
  Booking b=timer_item(timer_next());
  time_t start=b.start+timer_offset(b.clock);struct tm t={0};localtime_r(&start,&t);
  snprintf(s,sizeof(s),"%s待機 %02d:%02d %02uch",b.clock?"放送":"本体",t.tm_hour,t.tm_min,ch);
 }else if(v->marked)strcpy(s,"マークを記録");
 else if(v->muted)snprintf(s,sizeof(s),"%02uch    消音",ch);
 else snprintf(s,sizeof(s),"%02uch   音量 %u  %s",ch,v->gain,v->sequential?"SEQ":"");
 mid(129,2,WHITE,s);
}
static unsigned pulse,pressedX,pressedY,transition;
typedef struct {
 unsigned dest;
 int sx,sy,dx,dy;
 uint64_t start;
} CursorMove;
static CursorMove cursor;
static unsigned cursor_time(void){
 if(cursor.dest && cursor.start==UINT64_MAX)return 0;
 uint64_t now=stream_ticks();
 if(!cursor.dest || now<cursor.start || now-cursor.start>=LIVE_TPS/4)return 15;
 return (unsigned)((now-cursor.start)*60/LIVE_TPS);
}
static void cursor_xy(int *x,int *y,unsigned f){
 static const short ease[]={0,9,29,61,100,144,187,222,248,263,268,265,260,257,256,256};
 int u=ease[f];
 *x=cursor.sx+((cursor.dx-cursor.sx)*u+128)/256;
 *y=cursor.sy+((cursor.dy-cursor.sy)*u+128)/256;
 if(*x<32)*x=32;
 if(*y<36)*y=36;
}
void remote_cursor(unsigned from,unsigned to){
 unsigned a=chosen(from),b=chosen(to),frame=cursor_time();
 int x=0,y=0;
 if(a){x=33+63*((a-1)%3);y=38+44*((a-1)/3);}
 if(frame<15 && cursor.dest==from)cursor_xy(&x,&y,frame);
 cursor.dest=0;pulse=transition=0;page=DIAL_PAGE;
 if(!b || !to || to==from)return;
 int dx=33+63*((b-1)%3),dy=38+44*((b-1)/3);
 if(!a){x=dx;y=dy-17;}
 cursor=(CursorMove){to,x,y,dx,dy,live?UINT64_MAX:stream_ticks()};
}
static void cursor_stamp(unsigned ch,unsigned tick){
 unsigned b=chosen(ch);
 if(!b || !ch)return;
 int x=33+63*((b-1)%3),y=38+44*((b-1)/3);
 unsigned elapsed=cursor_time();
 if(cursor.dest==ch && elapsed<15){
  cursor_xy(&x,&y,elapsed);
  if(cursor.sx==cursor.dx && cursor.sy==cursor.dy)y-=elapsed*(15-elapsed)/10;
 }
 centre_skin(SK_POINTER+cursors[design][tick%cursorTicks[design]],x,y);
}
static void dial(unsigned ch,const LiveView *v){
 skin_at(SK_DIAL,0,0);
 bar(ch,v);
 char line[32];
 unsigned tick=(unsigned)(stream_ticks()/(LIVE_TPS/60));
 for(unsigned i=0;i<12;i++){
  unsigned c=key_to_channel(i+1);
  int x=2+(i%3)*63,y=16+(i/3)*44;
  bool on=c && c==ch && v;
  if(on)centre_skin(SK_LIT,x+31,y+22);
  unsigned col=on?(design==2?BLACK:WHITE):theme_text();
  unsigned id=skin_id(SK_NUM+i);
  if(!on && design<2){
   // Recolour only the dark numerals. Their original mask and shadow stay sharp.
   draw_id(id,x+31,y+12,true);
   const uint16_t *data=tiles+pictureOffset[id];
   unsigned w=data[0],h=data[1];
   for(unsigned j=0;j<h;j++)for(unsigned a=0;a<w;a++){
    unsigned tile=data[2+(j/8)*((w+7)/8)+a/8];
    if(tiles[tile*64+(j%8)*8+a%8])
     pixels[(y+11+j-h/2)*256+x+30+a-w/2]=design?0x850e:0x98e6;
   }
  }else draw_id(id,x+31,y+12,true);
  const Station *a=station(c);
  if(c && *area_name(c)){
   short_name(x+3,y+25,56,col,area_name(c));
  }else if(c && a->name[0] && a->name[0]!=65535){
   field(x+3,y+25,57,col,a->name);
  }else if(c){
   snprintf(line,sizeof(line),"%02u ch",c);mid(x+31,y+25,col,line);
  }else mid(x+31,y+25,!design?GRAY:col,"−−");
 }
 cursor_stamp(ch,tick);
 centre_skin(SK_CTRL+3,211,8);
 centre_skin(SK_CTRL+4,241,8);
 centre_skin(SK_ANT+(v && v->signal==10?6:0),227,29);
 centre_skin(SK_CTRL+cc_position(),227,61);
 centre_skin(SK_CTRL+5,227,98);
 /* These hit targets share exactly the same strip as press_panel().
  * Nothing can cover them, including a three-line lower caption. */
 fillbox(198,118,58,74,extended?YELLOW:INK);
 keycap(199,118,56,25,"予約");
 keycap(199,143,56,24,v?(rec_busy()?"停止":"●録画"):"検索");
 keycap(199,167,56,25,v && rec_capturing()?"ＴＶやん":"再生");
 if(extended || rec_busy())fillbox(198,143,3,24,rec_busy()?RED:YELLOW);
 if(v && cc_position()==CC_LOWER && cc_rows()){
  fillbox(0,127,198,65,BLACK);
  cc_lower_blit(pixels+130*256+3);
 }
}
bool remote_progress(void){
 if(!cursor.dest || live || page!=DIAL_PAGE)return false;
 // Receiver startup can reinitialise the clock or block on the SD card.
 // Start interpolation at the first real opportunity to publish frames.
 if(cursor.start==UINT64_MAX)cursor.start=stream_ticks();
 bool moving=cursor_time()<15;
 dial(cursor.dest,NULL);
 fillbox(0,0,194,16,GREEN);mid(96,2,WHITE,"受信準備中    Ｂ 中止");
 publish(bottom);
 if(!moving)cursor.dest=0;
 return moving;
}
static void show_epg(unsigned ch){
 char s[34];const Station *st=station(ch);
 const Programme *a=st->programme+(peekNext?1:0),*b=st->programme+(peekNext?0:1);
 guideLine=0;
 skin_at(BG_GUIDE,0,0);
 back_key();shortcut(19,"一覧");shortcut(56,page==GRID_PAGE&&!live?"全局":browseCh?"見る":"詳細");
 keycap(201,92,52,30,"▲");keycap(201,124,52,30,"▼");
 if(page==GRID_PAGE){
  if(design)fillbox(4,19,189,168,0xf79c);
  header(rows?"番組表   7 - 12":"番組表   1 - 6");
  for(unsigned i=0;i<6;i++){
   unsigned k=1+rows*6+i,c=key_to_channel(k);
   int y=19+i*28;
   const Station *u=station(c);
   unsigned col=c && c==ch?WHITE:INK;
   if(c && c==ch)fillbox(4,y,189,27,GREEN);
   else fillbox(4,y+26,189,1,GRAY);
   snprintf(s,sizeof(s),"%2u",k);txt(7,y+7,col,s);
   if(u->programme[0].valid){
    const Programme *show=&u->programme[0];
    snprintf(s,sizeof(s),"%02u:%02u  %02uch",show->start/3600,show->start/60%60,c);
    txt(27,y+1,col,s);short_name(107,y+1,81,col,area_name(c));
    field(27,y+14,162,col,show->title);
   }else{
    if(c){snprintf(s,sizeof(s),"%02uch %s",c,live && c==ch?"受信中":"未取得");
     short_name(110,y+7,78,col,area_name(c));}
    else strcpy(s,"未設定");
    txt(27,y+7,col,s);
   }
  }
  return;
 }
 snprintf(s,sizeof(s),peekNext?"次の番組   %02u ch":"番組表   %02u ch",ch);header(s);
 skin_at(SK_INFO+6,7,22);
 if(peekNext){fillbox(10,149,90,14,BLACK);txt(14,151,MINT,"現在の番組");}
 if(chosen(ch)){snprintf(s,sizeof(s),"%2u",chosen(ch));txt(12,23,WHITE,s);}
 if(st->name[0] && st->name[0]!=65535)field(45,23,134,WHITE,st->name);
 else if(*area_name(ch))txt(47,23,WHITE,area_name(ch));
 else txt(47,23,WHITE,"放送中の番組");
 if(a->valid){
  unsigned end=(a->start+a->duration)%86400;
  snprintf(s,sizeof(s),"%02u:%02u - %02u:%02u",a->start/3600,a->start/60%60,end/3600,end/60%60);
  txt(13,37,WHITE,s);
  unsigned line=0;int x=14;
  for(int part=0;part<2;part++){
   const uint16_t *q=part?a->detail:a->title;
   if(part && !detailMode)break;
   for(unsigned i=0;i<(part?185u:70u) && q[i]!=65535;i++){
    if(x+(q[i]<96?6:12)>185){++line;x=14;}
    if(line>=offset && line<offset+3)
     x=letter(x,55+14*(line-offset),q[i],part?WHITE:YELLOW);
    else x+=q[i]<96?6:12;
   }
   ++line;x=14;
  }
  guideLine=line;
  sprite(GENRE+512*a->genre,32,16,12,98);
  mid(77,101,WHITE,detailMode?"詳細":"番組名");
  if(line>3)txt(125,101,WHITE,"▼ 続き");
  if(!detailMode && a->detail[0]!=65535)mid(98,120,WHITE,"詳細で内容を表示");
 }else{
  mid(99,61,WHITE,guide_enabled()?(live && ch==selected?"番組情報を受信中":"選局すると取得します"):"番組情報はオフ");
  mid(99,78,WHITE,"一覧でほかの局を選択");
 }
 if(b->valid){
  snprintf(s,sizeof(s),"%02u:%02u",b->start/3600,b->start/60%60);txt(104,151,WHITE,s);
  field(12,168,172,WHITE,b->title);
 }else txt(14,169,WHITE,"未取得");
}
#include "area.inc"
#include "extras.inc"
static void settings(const LiveView *v){
 char w[24];
 skin_at(BG_GUIDE,0,0);header("詳細設定");back_key();
 static const char *const names[]={"音声同期","音量","消音","操作音","番組情報","映像読込"};
 for(int i=0;i<6;i++){
  int y=19+i*28;
  keycap(5,y,93,27,names[i]);
  if(i<2){
   keycap(99,y,24,27,"−");keycap(169,y,24,27,"＋");fillbox(124,y,44,27,WHITE);
  }else keycap(99,y,94,27,NULL);
 }
 shortcut(20,"初期値");shortcut(60,"地域");shortcut(100,"局設定");
 if(v)snprintf(w,sizeof(w),"%4u ms",avsync_ms());else strcpy(w,"視聴中");
 mid(146,27,INK,w);
 snprintf(w,sizeof(w),"%u / 8",v?v->gain:3);
 mid(146,55,INK,v?w:"視聴中");
 mid(146,83,buttonInk(),!v?"視聴中":v->muted?"ON":"OFF");
 mid(146,111,buttonInk(),soundEffects?"ON":"OFF");
 mid(146,139,buttonInk(),guide_enabled()?"ON":"OFF");
 mid(146,167,buttonInk(),!v?"視聴中":v->sequential?"一括":"標準");
}
/* The source menu sequences use five alternating two-VBlank cells.
 * Paint the old surface while the chosen key flashes, without sleeping
 * the demux or the audio refill loop. */
static unsigned fromPanel,toPanel,hitX,hitY;
static uint64_t touchStart;
static bool pressure(unsigned ch,const LiveView *v){
 if(!transition || page!=toPanel)return false;
 uint64_t now=stream_ticks();
 if(now<touchStart || now-touchStart>=LIVE_TPS/6)return false;
 unsigned step=(unsigned)((now-touchStart)*30/LIVE_TPS);
 bool lit=!(step&1);
 if(fromPanel==DIAL_PAGE && hitX>=194 && (hitY<16 || (hitY>=81 && hitY<118))){
  dial(ch,v);
  if(lit){
   if(hitY>=81)centre_skin(SK_PRESS+5,227,98);
   else if(hitX>=226)centre_skin(SK_PRESS+4,241,8);
   else centre_skin(SK_PRESS+3,211,8);
  }
  return true;
 }
 if((fromPanel!=CONFIG_PAGE && fromPanel!=TOOLS_PAGE) || hitX>=198 || hitY<16)return false;
 unsigned dest=page;page=fromPanel;extra_panel(v);page=dest;
 if(!lit)return true;
 if(fromPanel==CONFIG_PAGE){
  if(hitY<109)centre_skin(SK_OPTIONS+4,98,69);
  else{
   unsigned j=hitX<67?0:hitX<130?1:2;
   centre_skin(SK_OPTIONS+6+2*j,34+64*j,144);
  }
 }else if(hitY>=18 && hitY<190){
  unsigned j=(hitY-18)/58*2+(hitX>=98);
  if(j==3 || j==4)j=7-j;
  centre_skin(SK_TOOLS+4+j*2,50+96*(j%2),45+59*(j/2));
 }
 return true;
}
static void panel_ui(unsigned ch,const LiveView *v){
 if(pressure(ch,v))return;
 if(page==GAMES_PAGE)game_panel();
 else if(page>=CONFIG_PAGE || page==TOOLS_PAGE)extra_panel(v);
 else if(page==SET_PAGE)settings(v);
 else if(page==INFO_PAGE || page==GRID_PAGE)show_epg(page==INFO_PAGE && browseCh?browseCh:ch);
 else if(page==ASSIGN_PAGE){
  char s[40];list_panel(false);header("チャンネル設定");
  snprintf(s,sizeof(s),"ボタン  %u",assignKey);mid(98,35,INK,s);
  fillbox(10,58,177,42,GREEN);
  snprintf(s,sizeof(s),"物理  %02u ch",assignCh);mid(98,72,WHITE,s);
  mid(97,114,INK,"▲ ▼ で局を選びます");
  mid(97,135,INK,"決定でボタンに登録");
  mid(97,164,GRAY,"終了すると元に戻ります");
 }else dial(ch,v);
 animate_panel(ch);
}
void stream_show(const LiveView *v){
 if(reserve_active()){reserve_draw();return;}
 panel_ui(v->ch,v);
    publish(bottom);
}
void show_saving(void) {
 fillbox(0,0,256,192,BLACK);
 mid(128,82,WHITE,"ＳＤカードに保存中");
 mid(128,104,MINT,"電源を切らないでください");
 publish(bottom);
}
unsigned remote_target(void){return target;}
unsigned remote_activity(void){
 if(page==FRIEND_PAGE)return 1;
 if(page==GAMES_PAGE && toy.active)return toy.paused?8:2+toy.id;
 return 0;
}
unsigned remote_speed(void){return speeds[speedIndex];}
unsigned remote_change(void){if(motion_tick())++revision;return revision+guide_revision();}
void remote_begin(unsigned ch){
 reserve_reset();reserveUntil=0;
 ui_se(SE_YAN_END);
 cursor.dest=0;
 remember_visit();pageSeen=0;selected=target=ch;page=DIAL_PAGE;browseCh=0;peekNext=false;live=true;announced=0;pulse=transition=0;++revision;
}
static void assign(unsigned k,unsigned ch){
 page=ASSIGN_PAGE;assignKey=k;assignCh=ch?ch:selected;
}
static unsigned tune(unsigned ch){
 if(!ch)return 0;
 page=DIAL_PAGE;
 if(ch==selected && live)return 0;
 selected=target=ch;return KEYDIAL;
}
static unsigned press_panel(unsigned x,unsigned y){
 if(page==GAMES_PAGE){game_touch(x,y);return 0;}
 if(x>255 || y>191)return 0;
 ++revision;
 if(page==FRIEND_PAGE){
  if(x>=218 && y>=16 && y<72)yan_back();
  else yan_down(x,y);
  return 0;
 }
 if(page!=DIAL_PAGE && x>=198 && y>=(page==NOTE_PAGE?161u:154u)){
  if(!yan_back())panel_return();
  return 0;
 }
 if(page==ASSIGN_PAGE){
  if(x<198)return 0;
  if(y>=96){set_preset(assignKey,assignCh);return tune(assignCh);}
  if(y>=19)assignCh=13+((assignCh-13+(y<58?1:49))%50);
  return 0;
 }
 if(page==GRID_PAGE || page==INFO_PAGE){
  if(x<198 && page==GRID_PAGE && y>=18 && y<186){
   unsigned k=1+rows*6+(y-18)/28;
   unsigned c=key_to_channel(k);
   if(!c){assign(k,0);return 0;}
   if(!guide_parts(c))return tune(c);
   browseCh=c;peekNext=!(guide_parts(c)&1);page=INFO_PAGE;detailMode=true;offset=0;
   if(c==selected)guide_refresh();
   return 0;
  }
  if(page==INFO_PAGE && x<198 && y>=146 && y<187){
   if(guide_parts(browseCh?browseCh:selected)&(peekNext?1:2)){
    peekNext=!peekNext;detailMode=true;offset=0;
   }
   return 0;
  }
  if(x<198 || y<18)return 0;
  if(y<55){rows=page==GRID_PAGE?rows^1:(browseCh?rows:0);page=GRID_PAGE;peekNext=false;}
  else if(y<91){
   if(page==GRID_PAGE && !live){askWalk=true;return KEYSTOP;}
   if(page==INFO_PAGE && browseCh)return tune(browseCh);
   browseCh=0;page=INFO_PAGE;detailMode=true;offset=0;guide_refresh();
  }
  else if(page==GRID_PAGE)rows^=1;
  else if(y<129){if(offset)--offset;}
  else if(offset+3<guideLine)++offset;
  return 0;
 }
 if(page==TOOLS_PAGE || page>=CONFIG_PAGE)return extra_touch(x,y);
 if(page==SET_PAGE){
  if(x>=198){
   if(y<19)return 0;
   if(y<59)return live?KEYDEFAULT:0;
   if(y<98){if(rec_busy())return 0;askArea=true;return KEYSTOP;}
   assign(chosen(selected)?chosen(selected):1,selected);return 0;
  }
  if(y<19 || y>=187)return 0;
  unsigned n=(y-19)/28;
  if(n==3){soundEffects=!soundEffects;styleDirty=true;return 0;}
  if(n==4){guide_enable(!guide_enabled());return 0;}
  if(!live || (n<2 && x<98))return 0;
  if(n==0)return x<124?KEYAHEAD:x>=169?KEYDELAY:KEYDEFAULT;
  if(n==1)return x<124?KEYSOFT:x>=169?KEYLOUD:KEYMUTE;
  if(n==2)return KEYMUTE;
  if(n==5)return KEYMODE;
  return 0;
 }
 if(live && timer_button(x,y)){
  reserve_begin();return 0;
 }
 if(y<16){
  if(x>=194)page=x>=226?TOOLS_PAGE:CONFIG_PAGE;
  else if(live)return KEYMUTE;
  return 0;
 }
 if(live && cc_position()==CC_LOWER && cc_rows() && x<198 && y>=127){return KEYCAPTION;}
 if(x<198){
  unsigned col=x<65?0:x<128?1:2,k=1+3*((y-16)/44)+col;
  unsigned c=key_to_channel(k);
  if(c)return tune(c);
  assign(k,0);return 0;
 }
 if(y<43){page=SET_PAGE;return 0;}
 if(y<81)return KEYCAPTION;
 if(y<118){browseCh=0;peekNext=false;page=live?INFO_PAGE:GRID_PAGE;rows=offset=0;detailMode=false;guide_refresh();return 0;}
 if(y<167){if(live)return KEYREC;autosearch=true;return KEYSTOP;}
 if(live && rec_capturing()){
  page=FRIEND_PAGE;yan_enter();returnRoom=DIAL_PAGE;
  return 0;
 }
 askReplay=true;return KEYSTOP;
}
static unsigned touch_sound(unsigned old,unsigned x,unsigned y,unsigned result){
 if(old==GAMES_PAGE || old==FRIEND_PAGE || page==FRIEND_PAGE)return 0;
 if(old==DIAL_PAGE && page==TOOLS_PAGE)return UI_CUE(0);
 if(old==TOOLS_PAGE && page!=old)return page==DIAL_PAGE?SE_BACK:UI_CUE(0);
 if(result==KEYDIAL)return live?0:UI_CUE(10);
 if(result==KEYCAPTION)return UI_CUE(11);
 if(result==KEYREC)return UI_CUE(54);
 if(old==ASSIGN_PAGE && y>=96)return UI_CUE(13);
 if(page==ASSIGN_PAGE && old!=page)return UI_CUE(12);
 if(old==PICTURE_PAGE && old==page){
  if((x>=198 && y<100) || y>=132)return UI_CUE(19+brightness);
  if(y>=88)return UI_CUE(15+enlarge);
 }
 if(old==BOOK_PAGE && y>=145)return UI_CUE(x<98?55:56);
 if(old==TRIP_PAGE)return UI_CUE(x<198?72:75);
 if(old==REST_PAGE && page==REST_PAGE)return UI_CUE(26);
 if(old==SET_PAGE && y>130 && y<156)return SE_OK;
 if(old==NOTE_PAGE){
  if(y<17)return UI_CUE(54);
  if(y<161)return 0;
  if(x>=158)return UI_CUE(58);
 }
 if(autosearch || askWalk)return UI_CUE(23);
 if(old==DESIGN_PAGE && x<198)return UI_CUE(3+design%2);
 if(old==GRID_PAGE && old==page)return UI_CUE(rows?55:56);
 if(old==INFO_PAGE && old==page)return UI_CUE(y<129?61:62);
 if(old!=page)return page==DIAL_PAGE?UI_CUE(8):UI_CUE(7);
 return SE_BUTTON;
}
unsigned remote_touch(unsigned x,unsigned y){
 unsigned old=page;
 bool hadSound=soundEffects;
 unsigned r=press_panel(x,y);
 unsigned cue=touch_sound(old,x,y,r);
 if(hadSound && !soundEffects)ui_se(SE_OFF);
 else if(cue)ui_se(cue);
 if(old!=page){
  if(page==FRIEND_PAGE){transition=pulse=0;return r;}
  if(old==DIAL_PAGE && page==TOOLS_PAGE)toolReveal=stream_ticks()+LIVE_TPS/5;
  fromPanel=old;toPanel=page;hitX=x;hitY=y;touchStart=stream_ticks();
  bool press= ((old==TOOLS_PAGE || old==CONFIG_PAGE) && x<198) ||
             (old==DIAL_PAGE && x>=194 && (y<16 || (y>=81 && y<118)));
  transition=press?5:3;pulse=0;nextPulse=touchStart+LIVE_TPS/30;
 }
 else if(page!=GAMES_PAGE)pulse_key(x,y);
 return r;
}
static unsigned clipHeight,matchBase;
void replay_picture(const uint32_t *p,bool subtitles){
 IrqState key=irqLock();
 if(flipPending)page_flip();
 irqUnlock(key);
 volatile uint32_t *to=(volatile uint32_t *)(top+(currentPage^1)*65536);
 for(unsigned i=0;i<24*128;i++){to[i]=0x80008000u;to[168*128+i]=0x80008000u;}
 for(unsigned i=0;i<144*128;i++)to[24*128+i]=p[i];
 if(subtitles && clipHeight){
  const uint32_t *strip=cc_pixels();
  for(unsigned i=0;i<clipHeight*128;i++)to[(190-clipHeight)*128+i]=strip[i];
 }
 flipPending=1;
}
/* Status and library pages, outside the live player. */
#pragma GCC push_options
#pragma GCC optimize ("Os")
static void badge(unsigned ch){
 if(!chosen(ch))return;
 unsigned key=chosen(ch);
 fillbox(0,0,64,24,BLACK);
 number(0,4,key);txt(44,7,WHITE,"ch");
}
void show_step(const char *name,unsigned pct){
 volatile uint16_t *v=top;
 fillbox(5,157,248,18,BLACK);
 mid(128,161,WHITE,name);
 for(unsigned y=157;y<175;y++)for(unsigned x=5;x<251;x++)v[y*256+x]=pixels[y*256+x];
 for(unsigned x=0;x<230;x++){
  unsigned c=x*100<230*pct?MINT:0x9ce7;
  for(unsigned y=134;y<142;y++)v[y*256+13+x]=c;
 }
}
static void reservation_status(char *s,size_t n);
void render(const Report *r){
 menu_page();char s[96];live=false;
 if(r->state==MENU){
  if(page==GAMES_PAGE){game_help();panel_ui(r->channel,NULL);publish(bottom);return;}
  blit(HELLO,256,192,0,0);
  mid(128,116,WHITE,localities[areaID].name);
  mid(128,133,WHITE,"↑ 予約   Ｙ 再生   Ｌ 番組表");
  if(walked){
   unsigned total,now,next;
   guide_total(&total,&now,&next);
   snprintf(s,sizeof(s),"番組表 %u局   現在 %u   次 %u",total,now,next);mid(128,152,MINT,s);
  }else mid(128,152,MINT,"DSTV+ 1.24  Ｌ 番組表の取得");
  if(saveIssue)strcpy(s,"地域設定を保存できません");
  else if(cacheIssue)strcpy(s,"番組表を保存できません");
  else if(timer_next()>=0 || timer_status()!=T_OK)reservation_status(s,sizeof(s));
  else if(r->saved && r->number && r->areaMs)snprintf(s,sizeof(s),"AV%06u.LOG   %u.%u 秒",r->number,r->areaMs/1000,r->areaMs/100%10);
  else if(r->saved && r->number)snprintf(s,sizeof(s),"AV%06u.LOG  保存済み",r->number);
  else strcpy(s,"番号をタッチして選局");
  mid(128,174,WHITE,s);
  publish(top);panel_ui(r->channel,NULL);publish(bottom);return;
 }
 fillbox(0,0,256,192,BLACK);
 if(r->state>=CHECK && r->state<=CAPTURE){
  unsigned t=(unsigned)(stream_ticks()/(LIVE_TPS/12));
  title_cell(22+(t%10>=7?1+t%4:0),59,81);
  title_cell(27+(t%10>=7?1+t%4:0),181,104);
  const char *status=r->recovering?"受信を復旧しています":r->state==CHECK?"カードを確認しています":r->state==LOAD?"データを読み込んでいます":
    r->state==START?"受信機を準備しています":r->state==UPLOAD?"ＤＳテレビを準備しています":
    r->state==TUNE?"チャンネルを選んでいます":"映像と音声を受信しています";
  mid(128,23,WHITE,status);publish(top);
  show_step(r->stage,r->percent);
  dial(r->channel,NULL);fillbox(0,0,194,16,GREEN);
  mid(96,2,WHITE,r->recovering?"再選局中    Ｂ 中止":"受信準備中    Ｂ 中止");
  publish(bottom);return;
 }
 if(r->channel)badge(r->channel);
 snprintf(s,sizeof(s),r->channel?"%02u ch":"自動検索",r->channel);
 txt(192,10,WHITE,s);
 mid(128,57,r->state==PLAYED?MINT:YELLOW,statusText[r->state][0]);
 mid(128,82,WHITE,statusText[r->state][1]);
 mid(128,113,MINT,"Ａ または Ｂ でリモコンへ");
 if(viewing && r->previewCh)memcpy(pixels,preview_pixels(),sizeof(pixels));
 publish(top);
 if(!viewing)show_step(r->stage,r->percent);
 dial(r->channel,NULL);
 if(r->state>=DONE || r->state==SDFAIL){
  fillbox(0,60,256,74,BLACK);
  if(r->saved)snprintf(s,sizeof(s),"AV%06u.LOG  保存済み",r->number);
  else snprintf(s,sizeof(s),"SD   %u",r->error);
  mid(128,74,WHITE,s);mid(128,99,MINT,"Ａ でリモコンに戻る");
 }else{
  fillbox(0,0,194,16,GREEN);
  mid(96,2,WHITE,"受信準備中  Ｂ 中止");
 }
 publish(bottom);
}
static uint64_t clipDraw;
bool replay_room_frame(const uint32_t *p,const TVText *c,unsigned ch,bool reset){
 if(!clipFrame){
  visits=0;matchBase=yan_matched();sceneBase=sceneChanges;wordBase=yan_reactions(false);
  genreBase=yan_reactions(true);lineBase=yan_native();
 }
 clipFrame=p;clipChannel=ch;
 bool change=reset || c->count!=clipText.count || memcmp(c->rows,clipText.rows,3) ||
             memcmp(c->text,clipText.text,c->count*2);
 if(change){++clipRev;clipHeight=cc_replay_strip(c);}
 memcpy(&clipText,c,8+2*c->count);
 if(page==FRIEND_PAGE){
  if(reset){words_reset();room.sayEnd=previewUntil=0;}
  yan_picture((const uint16_t*)p);
  if(reset)room.scene=sceneChanges;
 }
 return change;
}
void replay_room_end(Replay *r){
 if(!clipFrame)return;
 r->matched=yan_matched()-matchBase;
 r->visits=visits;r->scene=sceneChanges-sceneBase;
 r->captions=yan_reactions(false)-wordBase;r->genre=yan_reactions(true)-genreBase;
 r->quotes=yan_native()-lineBase;
 if(page==FRIEND_PAGE){room.held=-1;room.raised=false;ui_se(SE_YAN_END);}
 page=DIAL_PAGE;clipFrame=NULL;clipText=(TVText){0};transition=pulse=0;
}
unsigned replay_buttons(unsigned k,unsigned held,unsigned x,unsigned y){
 bool open=page==FRIEND_PAGE;
 if(!(k&KEY_B) && ((k&KEY_R) || (!open && (k&KEY_TOUCH) && x>=133 && x<196 && y>=17 && y<42))){
  ui_se(1);return RB_CC;
 }
 if(open){
  if(k&(KEY_B|KEY_SELECT)){yan_back();return RB_DRAW;}
  if(k&KEY_TOUCH){
   if(x>=218 && y>=16 && y<72)yan_back();else yan_down(x,y);
   return RB_DRAW;
  }
  if(held&KEY_TOUCH)yan_move(x,y);else yan_up();
  if(room_tick() && !k)return RB_DRAW;
  if(!k && stream_ticks()>=clipDraw){clipDraw=stream_ticks()+LIVE_TPS/24;return RB_DRAW;}
 }else{
  if(k&KEY_B)return RB_BACK;
  if(clipFrame && ((k&KEY_SELECT) || ((k&KEY_TOUCH) && x>=198 && y>=113 && y<152))){
   ++visits;page=FRIEND_PAGE;transition=pulse=0;
   yan_enter();returnRoom=DIAL_PAGE;clipDraw=0;
   yan_picture((const uint16_t*)clipFrame);room.scene=sceneChanges;
   return RB_DRAW;
  }
 }
 if(!k)return 0;
 ui_se(1);
 if(k&(KEY_A|KEY_START))return RB_PAUSE;
 if(k&KEY_LEFT)return RB_REW;
 if(k&KEY_RIGHT)return RB_FWD;
 if(k&KEY_UP)return RB_LOUD;
 if(k&KEY_DOWN)return RB_SOFT;
 if(k&KEY_X)return RB_MUTE;
 if(k&KEY_Y)return RB_TOP;
 if(!open && (k&KEY_TOUCH)){
  if(x>=198){
   if(y>=154)return RB_BACK;
   if(y>=25 && y<=64)return RB_TOP;
   if(y>=72 && y<=112)return RB_NEXT;
  }else if(y>=50 && y<=81)return RB_SEEK+(x<10?0:x>189?180:x-9);
  else if(y>=94 && y<136)return x<68?RB_REW:x<131?RB_PAUSE:RB_FWD;
  else if(y>=139)return x<68?RB_SOFT:x<131?RB_MUTE:RB_LOUD;
 }
 return 0;
}
static void play_time(char *s,unsigned n){
 unsigned sec=(unsigned)(((uint64_t)n*3200+23802)/47605);
 snprintf(s,16,"%02u:%02u",sec/60,sec%60);
}
void replay_screen(const Replay *r){
 if(page==FRIEND_PAGE && clipFrame){
  clipPaused=r->pause;clipSeconds=(unsigned)(((uint64_t)r->position*3200+23802)/47605);
  friend_screen();publish(bottom);return;
 }
 char a[16],b[16],s[48];
 skin_at(BG_GUIDE,0,0);back_key();
 if(design)fillbox(4,19,189,73,0xf79c);
 shortcut(25,"先頭");shortcut(72,"次へ");shortcut(115,"ＴＶやん");
 keycap(5,94,62,40,"−10秒");keycap(68,94,62,40,r->pause?"再生":"一時停止");keycap(131,94,62,40,"＋10秒");
 keycap(5,139,62,45,"音量 −");keycap(68,139,62,45,r->mute?"音を出す":"消音");keycap(131,139,62,45,"音量 ＋");
 header(r->loading?"読み込み中":r->pause?"一時停止":"録画再生");
 snprintf(s,sizeof(s),"R%06u.AVI",r->num);
 mid(70,24,INK,s);
 keycap(134,18,59,22,r->ccOn?"字幕 入":"字幕 切");
 play_time(a,r->position);play_time(b,r->n);
 snprintf(s,sizeof(s),"%s / %s    音量 %u",a,b,r->mute?0:r->gain);mid(99,41,INK,s);
 fillbox(9,59,181,11,GRAY);
 unsigned pos=r->position*180/(r->n>1?r->n-1:1);
 fillbox(9,59,pos+1,11,GREEN);fillbox(7+pos,56,5,17,INK);
 if(r->old)mid(98,77,INK,"旧形式  音声補正あり");
 else if(r->ch){snprintf(s,sizeof(s),"%02uch   補正 %u ms 済",r->ch,r->delay);mid(98,77,INK,s);}
 else mid(98,77,INK,"バーをタッチして移動");

 publish(bottom);
}
static void list_screen(unsigned *items,unsigned n,unsigned choice,int error){
 menu_page();
 blit(HELLO,256,192,0,0);
 fillbox(0,120,256,72,BLACK);
 unsigned last=replay_log_id();
 if(last){
  char label[42];snprintf(label,sizeof(label),"録画一覧    RP%06u.LOG",last);
  mid(128,138,MINT,label);
 }else mid(128,138,MINT,"録画一覧");
 mid(128,163,WHITE,"Ａ 再生・一時停止    Ｂ 戻る");
 publish(top);
 list_panel(false);
 char s[58],a[16];snprintf(s,sizeof(s),"録画一覧   %u/%u",choice/6+1,n?(n+5)/6:1);header(s);
 if(!n){mid(99,72,INK,"録画がありません");mid(99,99,INK,"視聴中にSTARTで録画");}
 for(unsigned i=0;i<6 && i+choice/6*6<n;i++){
  unsigned j=i+choice/6*6;int y=18+28*i;
  unsigned c=choice==j?WHITE:INK;
  if(j==choice)fillbox(4,y,189,27,GREEN);else fillbox(4,y+26,189,1,GRAY);
  Movie m=movie_info(items[j]);
  snprintf(s,sizeof(s),"R%06u.AVI",m.id);
  txt(10,y+8,c,s);
  if(m.valid){
   snprintf(a,sizeof(a),"%02u:%02u",m.seconds/60,m.seconds%60);
   if(m.ch)snprintf(s,sizeof(s),"%02uch  %s",m.ch,a);
   else snprintf(s,sizeof(s),"%s  %s",m.old?"1.9 ":"1.10",a);
   txt(101,y+8,c,s);
  }else txt(105,y+8,c,"形式エラー");
 }
 if(error<0){
  fillbox(0,64,256,62,BLACK);
  mid(128,75,ORANGE,error==-1?"録画の形式か索引を確認":error==-2?"メモリ不足":error==-3?"ＳＤ読み込みエラー":error==-5?"時計の準備に失敗":"音声の準備に失敗");
  mid(128,99,WHITE,"タッチで戻る");
 }
 publish(bottom);
}
#pragma GCC pop_options
#define EFFECT_MASK ((1u<<6)|(1u<<7)|(1u<<8)|(1u<<9))
_Static_assert(!(EFFECT_MASK&PCM_MASK),"effect channels must not stop the receiver");
void ui_se(unsigned type){

 static unsigned last;
 if(!type){soundStop(EFFECT_MASK);return;}
 if(type==SE_YAN_END){soundStop(1u<<9);return;}
 if(!soundEffects || type>SE_TITLE || !cues[type].len)return;
 // Don't steal a broadcast channel. A single start keeps the title in phase.
 unsigned first=type==SE_TITLE?6:type==UI_CUE(64)?9:type>=GW_CUE(0)?8:6+(last++&1u);
 unsigned count=type==SE_TITLE?2:1;
 unsigned mask=((1u<<count)-1)<<first;
 soundStop(mask);
 for(unsigned i=0;i<count;i++){
  unsigned id=type+i;
  soundPreparePcm(first+i,cues[id].gain,count==1?64:i*127,cues[id].timer,
    SoundMode_OneShot,SoundFmt_ImaAdpcm,_binary_ui_bin_start+cues[id].pos,0,cues[id].len);
 }
 soundStart(mask);
}
unsigned pcm_long(const uint32_t *l,const uint32_t *r,unsigned n,unsigned gain){
 soundPreparePcm(4,gain,0,PCM_TIMER,SoundMode_Repeat,SoundFmt_Pcm16,l,0,n);
 soundPreparePcm(5,gain,127,PCM_TIMER,SoundMode_Repeat,SoundFmt_Pcm16,r,0,n);
 soundStart(PCM_MASK);return pcm_check();
}
void replay_rest(void){threadSleep(2500);}
unsigned replay_input(void){
 scanKeys();
 unsigned k=keysDown(),held=keysHeld();
 if(pmShouldReset() || timer_near() || (held&KEY_LID))return RB_BACK;
 touchPosition pos={0};if((k|held)&KEY_TOUCH)touchRead(&pos);
 return replay_buttons(k,held,pos.px,pos.py);
}
static void library(void){
 unsigned *items,n=movies(&items),choice=0;
 int error=0;
 list_screen(items,n,choice,0);
 while(pmMainLoop()){
  threadWaitForVBlank();scanKeys();unsigned k=keysDown();
  if((keysHeld()&KEY_LID) || timer_near())break;
  if(!k)continue;
  if(error<0){error=0;list_screen(items,n,choice,0);continue;}
  if(k&KEY_B)break;
  if(k&KEY_TOUCH){
   touchPosition t;touchRead(&t);unsigned x=t.px,y=t.py;
   if(x>=198){
    if(y>=154)break;
    if(y>=19 && y<136)k|=y<58?KEY_LEFT:y<96?KEY_RIGHT:KEY_A;
   }else if(y>=18 && y<186){
    unsigned i=choice/6*6+(y-18)/28;
    if(i<n){choice=i;k|=KEY_A;}
   }
  }
  if(!n)continue;
  ui_se(1);
  if(k&KEY_UP)choice=choice?choice-1:n-1;
  if(k&KEY_DOWN)choice=(choice+1)%n;
  if(k&KEY_LEFT)choice=choice>=6?choice-6:(n-1)/6*6;
  if(k&KEY_RIGHT)choice=choice/6*6+6<n?choice/6*6+6:0;
  if(k&KEY_A){
   do{
    menu_page();fillbox(0,0,256,192,BLACK);mid(128,89,WHITE,"録画を読み込んでいます");publish(top);
    error=replay(items[choice]);
    if(error==RB_NEXT)choice=(choice+1)%n;
   }while(error==RB_NEXT && !pmShouldReset());
  }
  list_screen(items,n,choice,error);
 }
 free(items);ui_se(2);
}
/* Keep -O2 on the live renderer. Use compact code for the editor, startup and standby loop. */
#pragma GCC push_options
#pragma GCC optimize ("Os")
#include "reserve.inc"
#include "startup.inc"
static int setup_help(enum PackStatus result,bool sd){
 consoleDemoInit();
 iprintf("\n  DSTV+ 1.24\n  ---------------------------\n\n");
 if(!sd)iprintf("  Cannot mount the 3DS SD.\n  TWL mode and SD required.\n");
 else{
  static const char *const why[]={"OK","File not found","Cannot read file","Wrong version","File damaged","Incompatible card data"};
  iprintf("  %s\n\n  On a PC, run Prepare.cmd\n  with your own DS TV dump.\n\n  Copy the generated file to\n  /DSTV/AV117.BIN\n  on your 3DS SD card.\n",why[result]);
 }
 iprintf("\n  B / START: Exit\n");
 while(pmMainLoop()){threadWaitForVBlank();scanKeys();if(keysDown()&(KEY_B|KEY_START))break;}
 return 1;
}
int main(void) {
 bool sd=isDSiMode() && fatInitDefault();
 if(!sd)return setup_help(PACK_READ,false);
 enum PackStatus packStatus=read_pack();
 if(packStatus!=PACK_OK)return setup_help(packStatus,true);
 DC_FlushRange(_binary_ui_bin_start,sizeof _binary_ui_bin_start);
 lcdMainOnTop();
 videoSetMode(MODE_5_2D);videoSetModeSub(MODE_5_2D);
 vramSetBankA(VRAM_A_MAIN_BG);vramSetBankB(VRAM_B_MAIN_BG_0x06020000);
 vramSetBankC(VRAM_C_SUB_BG);
 top=bgGetGfxPtr(bgInit(3,BgType_Bmp16,BgSize_B16_256x256,0,0));
 bottom=bgGetGfxPtr(bgInitSub(3,BgType_Bmp16,BgSize_B16_256x256,0,0));
 irqSet(IRQ_VBLANK,display_interrupt);irqEnable(IRQ_VBLANK);
 pcm_boot();start_clock();guide_enable(true);
 Report r={.state=MENU,.stage="READY",.channel=selected};
 apply_area(SKYTREE);boot_frame(0);errno=0;
 if(!atlas_start()){fillbox(0,0,256,192,BLACK);mid(128,86,WHITE,"メモリ不足");publish(top);while(pmMainLoop()){threadWaitForVBlank();scanKeys();if(keysDown()&(KEY_B|KEY_START))break;}return 1;}
 timer_load();timer_idle();read_style();load_scores();words_init();book=calloc(CAPTURED,sizeof(*book));intro(&r);
 unsigned refresh=0;
 while(pmMainLoop()){
  threadWaitForVBlank();scanKeys();
  unsigned k=keysDown();
  timer_idle();
  unsigned automatic=(keysHeld()&KEY_LID)?0:timer_arm();
  if(automatic){
   if(page==GAMES_PAGE)save_scores();
   memo_release();viewing=false;r.state=MENU;page=DIAL_PAGE;
   transition=pulse=cursor.dest=0;askReplay=askWalk=askArea=autosearch=false;
   selected=automatic;k=KEY_A;
  }
  if(r.state!=MENU){
   if((k&KEY_X) && r.previewCh){viewing=!viewing;render(&r);continue;}
   if(!(k&(KEY_B|KEY_A|KEY_TOUCH)))continue;
   k=0;viewing=false;r.state=MENU;page=DIAL_PAGE;refresh=0;
  }
  if(page==GAMES_PAGE){
   if(k&KEY_TOUCH){touchPosition p;touchRead(&p);game_touch(p.px,p.py);}
   else game_keys(k);
   if(k || motion_tick() || !refresh){render(&r);refresh=120;}
   if(page!=GAMES_PAGE)save_scores();
   --refresh;continue;
  }
  if((page==NOTE_PAGE || page==FRIEND_PAGE) && !k && (keysHeld()&KEY_TOUCH)){touchPosition p;touchRead(&p);memo_drag(p.px,p.py);if(page==NOTE_PAGE)refresh=0;}
  if(!(keysHeld()&KEY_TOUCH))memo_release();
  if(k&KEY_B){if(!page)break;if(!yan_back()){panel_return();ui_se(SE_BACK);}refresh=0;continue;}
  if(k&KEY_START)break;
  bool openTimer=page==DIAL_PAGE && (k&KEY_UP);
  if(page==DIAL_PAGE && (k&KEY_TOUCH)){
   touchPosition t;touchRead(&t);openTimer=timer_button(t.px,t.py);
  }
  if(openTimer){
   ui_se(SE_BUTTON);reserve_menu();refresh=0;continue;
  }
  unsigned action=0,prior=selected;
  if(k&KEY_TOUCH){
   touchPosition p;touchRead(&p);action=remote_touch(p.px,p.py);
   if(styleDirty && !live)save_style();
  }else if(k)ui_se(k&KEY_SELECT?UI_CUE(11):(k&(KEY_LEFT|KEY_RIGHT))?UI_CUE(10):k&(KEY_L|KEY_X)?UI_CUE(23):SE_BUTTON);
  if(k&KEY_Y)askReplay=true;
  if(k&KEY_L)askWalk=true;
  if((k&KEY_A) && page==INFO_PAGE && browseCh)action=tune(browseCh);
  if((k&KEY_SELECT) || action==KEYCAPTION)cc_menu();
  if(k&(KEY_LEFT|KEY_RIGHT)){
   page=DIAL_PAGE;selected=13+((selected-13+((k&KEY_RIGHT)?1:49))%50);
  }
  if(prior!=selected)remote_cursor(prior,selected);
  if(!askWalk && !askArea && !askReplay && (autosearch || action==KEYDIAL || (k&(KEY_A|KEY_X)))){
   bool scan=autosearch || (k&KEY_X);
   page=DIAL_PAGE;autosearch=false;
   if(scan)cursor.dest=0;
   else if(cursor.dest)cursor.start=UINT64_MAX;
   run_receiver(&r,scan?0:selected,automatic || !(keysHeld()&KEY_R));
   timer_reset_arm();timer_idle();
   cursor.dest=0;save_style();
   if(r.saved){
    int updated=guide_store(areaID);
    if(updated>0)walked=true;
    cacheIssue=updated<0;
   }
   live=false;page=DIAL_PAGE;save_scores();
   if(r.channel>=13 && r.channel<=62)selected=r.channel;
   if(!askWalk && !askArea && !askReplay && r.state!=PLAYED && r.state!=CANCEL)continue;
   r.state=MENU;k=0;refresh=0;
  }
  if(askWalk){
   askWalk=false;page=DIAL_PAGE;
   guide_clear_list();guide_enable(true);acquire(&r);
   refresh=0;k=0;
   if(r.state!=MENU)continue;
  }
  if(askArea){
   askArea=false;page=DIAL_PAGE;transition=pulse=0;
   if(region_menu()){
    if(autoGuide)acquire(&r);
    else walked=guide_recall(areaID)>0;
   }
   refresh=0;k=0;
   if(r.state!=MENU)continue;
  }
  if(askReplay){
   askReplay=false;page=DIAL_PAGE;rec_release();library();r.state=MENU;refresh=0;
  }
  if(k || !refresh || autosearch || motion_tick()){
   r.channel=selected;render(&r);refresh=120;
  }
  --refresh;
 }
 save_style();save_scores();
 soundStop(PCM_MASK|EFFECT_MASK);soundSynchronize();
 return 0;
}
#pragma GCC pop_options
