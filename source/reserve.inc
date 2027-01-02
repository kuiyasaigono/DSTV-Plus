/* Existing bookings retain the chosen wall time until an explicit edit.
 * The editor owns a draft. The scheduler sees it only after SD readback. */
enum { TAB_H=22, CLOCK_Y=23, CLOCK_W=48, ROW_Y=48, ROW_STEP=27 };
typedef struct { int64_t day; unsigned ch,from,to; uint32_t clock; } Editor;
static const char *clock_name(uint32_t tag){return tag?"放送":"本体";}
static void countdown(char *s,size_t n,int64_t left){
 if(left<=0)snprintf(s,n,"開始時刻を確認");
 else if(left<120)snprintf(s,n,"あと%ld秒",(long)left);
 else if(left<3600)snprintf(s,n,"あと%ld分%02ld秒",(long)(left/60),(long)(left%60));
 else if(left<86400)snprintf(s,n,"あと%ld時間%02ld分",(long)(left/3600),(long)(left/60%60));
 else snprintf(s,n,"あと%ld日%ld時間",(long)(left/86400),(long)(left/3600%24));
}
static int64_t midnight(time_t t){
 struct tm v;
 if(t<=0 || !localtime_r(&t,&v))return 0;
 return (int64_t)t-v.tm_hour*3600-v.tm_min*60-v.tm_sec;
}
static Editor make_editor(Booking b,time_t now,int64_t tv){
 if(!b.ch){
  b.clock=timer_clock(now,tv);
  int64_t wall=(int64_t)now+timer_offset(b.clock);
  b.start=(wall/60+3)*60;b.end=b.start+1800;
  b.ch=selected>=13 && selected<=62?selected:27;
 }else{
  b.start+=timer_offset(b.clock);b.end+=timer_offset(b.clock);
 }
 int64_t day=midnight((time_t)b.start);
 return (Editor){day,b.ch,(unsigned)((b.start-day)/60)%1440,(unsigned)((b.end-day)/60)%1440,b.clock};
}
static Editor open_slot(unsigned i,time_t now){
 return make_editor(timer_item(i),now,guide_wall());
}
static Booking draft(const Editor *v){
 int64_t base=v->day-timer_offset(v->clock);
 return (Booking){base+v->from*60,base+v->to*60+(v->to<v->from?86400:0),v->ch,v->clock};
}
static void reservation_status(char *s,size_t n){
 int id=timer_next();
 if(timer_status()==T_WRITE){snprintf(s,n,"予約のＳＤ保存を確認");return;}
 if(id>=0){
  Booking b=timer_item(id);time_t t=b.start+timer_offset(b.clock);struct tm v;
  if(localtime_r(&t,&v)){
   snprintf(s,n,"予約%u  %s %02d/%02d %02d:%02d  %02uch",id+1,clock_name(b.clock),v.tm_mon+1,v.tm_mday,v.tm_hour,v.tm_min,(unsigned)b.ch);
   return;
  }
 }
 if(timer_status()==T_SAVED)snprintf(s,n,"予約を保存  R%06u.AVI",timer_clip());
 else if(timer_status()==T_CANCEL)snprintf(s,n,"予約録画を中止しました");
 else if(timer_status()==T_FAILURE || timer_status()==T_MISSED)snprintf(s,n,"予約録画できませんでした");
 else snprintf(s,n,"右の予約をタッチ");
}
static void timer_cell(int x,int y,int w,const char *value,bool on){
 int h=ROW_STEP-1;
 fillbox(x,y,w,h,on?GREEN:0xf7be);
 keycap(x+1,y+1,28,h-2,"−");keycap(x+w-29,y+1,28,h-2,"＋");
 mid(x+w/2,y+(h-11)/2,on?WHITE:INK,value);
}
static void clock_key(int x,const char *name,bool active){
 fillbox(x+1,CLOCK_Y,CLOCK_W-2,23,active?MINT:GRAY);
 fillbox(x+2,CLOCK_Y+1,CLOCK_W-4,21,active?GREEN:BLACK);
 mid(x+CLOCK_W/2,CLOCK_Y+6,active?WHITE:GRAY,name);
}
static void show_reserve(const Editor *v,unsigned slot,unsigned fieldNo,const char *msg,time_t now){
 time_t wall=now+timer_offset(v->clock);
 struct tm t={0};localtime_r(&wall,&t);
 char s[96],left[48];
 countdown(left,sizeof(left),draft(v).start-now);
 if(!live){
 menu_page();fillbox(0,0,256,192,BLACK);fillbox(0,0,256,26,GREEN);
 txt(9,7,WHITE,"録画予約");
 snprintf(s,sizeof(s),"%s %02d/%02d  %02d:%02d:%02d",clock_name(v->clock),t.tm_mon+1,t.tm_mday,t.tm_hour,t.tm_min,t.tm_sec);
 txt(113,7,WHITE,s);
 for(unsigned i=0;i<TIMER_COUNT;i++){
  int y=29+i*24;Booking b=timer_item(i);
  if(i==slot)fillbox(3,y,250,22,INK);
  snprintf(s,sizeof(s),"%u",i+1);
  txt(12,y+6,i==slot?YELLOW:MINT,s);
  if(!b.ch)txt(35,y+6,GRAY,"空き");
  else{
   time_t a=b.start+timer_offset(b.clock),z=b.end+timer_offset(b.clock);struct tm u={0},w={0};
   localtime_r(&a,&u);localtime_r(&z,&w);
   snprintf(s,sizeof(s),"%02d/%02d  %02d:%02d - %02d:%02d  %02uch",u.tm_mon+1,u.tm_mday,u.tm_hour,u.tm_min,w.tm_hour,w.tm_min,(unsigned)b.ch);
   txt(32,y+6,WHITE,s);txt(215,y+6,b.clock?MINT:YELLOW,clock_name(b.clock));
  }
 }
 mid(128,132,YELLOW,msg?msg:left);
 mid(128,154,WHITE,"予約の２０秒前に自動選局");
 mid(128,173,MINT,"SELECT 時計  Ｙ 枠  左右で変更");
 publish(top);
 }
 fillbox(0,0,256,192,INK);
 for(unsigned i=0;i<TIMER_COUNT;i++){
  int x=i*64;
  fillbox(x+1,0,62,TAB_H,slot==i?GREEN:BLACK);
  Booking saved=timer_item(i);
  const char *state=!saved.ch?"空き":slot==i && saved.clock!=v->clock?"変更":clock_name(saved.clock);
  snprintf(s,sizeof(s),"%u %s",i+1,state);
  mid(x+32,5,WHITE,s);
 }
 clock_key(0,v->clock?"●放送":"放送",v->clock!=0);
 clock_key(CLOCK_W,v->clock?"本体":"●本体",!v->clock);
 if(msg)mid(176,CLOCK_Y+6,YELLOW,msg);
 else{
  snprintf(s,sizeof(s),"%02d:%02d:%02d",t.tm_hour,t.tm_min,t.tm_sec);
  txt(101,CLOCK_Y+6,WHITE,s);
  mid(203,CLOCK_Y+6,draft(v).start>now?MINT:YELLOW,left);
 }
 int start=ROW_Y,step=ROW_STEP,label=start+7;
 txt(6,label,WHITE,"選局");txt(6,label+step,WHITE,"日付");
 txt(6,label+step*2,WHITE,"開始");txt(6,label+step*3,v->to<v->from?YELLOW:WHITE,v->to<v->from?"翌日":"終了");
 snprintf(s,sizeof(s),"%02uch  リモコン %02u",v->ch,chosen(v->ch));
 if(*area_name(v->ch))snprintf(s,sizeof(s),"%02uch  %s",v->ch,area_name(v->ch));
 else if(!chosen(v->ch))snprintf(s,sizeof(s),"%02uch",v->ch);
 timer_cell(36,start,219,s,fieldNo==0);
 time_t d=v->day;localtime_r(&d,&t);
 snprintf(s,sizeof(s),"%04d/%02d/%02d",t.tm_year+1900,t.tm_mon+1,t.tm_mday);
 timer_cell(36,start+step,219,s,fieldNo==1);
 for(unsigned i=0;i<2;i++){
  unsigned m=i?v->to:v->from;int y=start+step*(2+i);
  snprintf(s,sizeof(s),"%02u 時",m/60);timer_cell(36,y,108,s,fieldNo==2+i*2);
  snprintf(s,sizeof(s),"%02u 分",m%60);timer_cell(147,y,108,s,fieldNo==3+i*2);
 }
 keycap(1,158,81,33,"Ｂ 戻る");keycap(84,158,81,33,"Ｘ 取消");keycap(167,158,88,33,"Ａ 登録");
 publish(bottom);
}
static void adjust(Editor *v,unsigned f,int delta,int64_t today){
 if(f==0)v->ch=13+((int)v->ch-13+50+delta)%50;
 else if(f==1){
  v->day+=delta*86400;
  if(v->day<today)v->day=today;
  if(v->day>today+30*86400)v->day=today+30*86400;
 }else{
  unsigned *p=f<4?&v->from:&v->to;
  int m=(int)*p;
  *p=f%2?(m+1440+delta)%1440:(m+1440+delta*60)%1440;
 }
}
/* The same editor is driven by VBlank in standby and by the player's
 * key service in LIVE. Live draws only to the lower display. */
static struct {
 Editor value;
 unsigned slot,fieldNo,repeatKey;
 uint64_t repeatAt;
 bool opened,confirm,waiting,clearing;
 const char *msg;
} editPane;
static void reserve_reset(void){editPane.opened=false;}
bool reserve_active(void){return editPane.opened && live;}
static void reserve_begin(void){
 if(live && (timer_locked() || timer_near())){
  reserveNote=rec_busy()?"録画中は変更不可":"予約の準備中";
  reserveUntil=stream_ticks()+LIVE_TPS*2;++revision;return;
 }
 memset(&editPane,0,sizeof(editPane));
 editPane.opened=true;
 while(editPane.slot<TIMER_COUNT-1 && timer_item(editPane.slot).ch)++editPane.slot;
 editPane.value=open_slot(editPane.slot,time(NULL));
 ++revision;
 if(live)log_event("TIMER_UI open=1 ch=%u",selected);
}
static void reserve_draw(void){
 show_reserve(&editPane.value,editPane.slot,editPane.fieldNo,editPane.msg,time(NULL));
}
static void reserve_finish(bool saved){
 if(live)log_event("TIMER_UI open=0 saved=%u",saved);
 editPane.opened=false;++revision;
 if(saved){
  static char savedText[64];
  Booking b=timer_item(editPane.slot);
  char left[48];countdown(left,sizeof(left),b.start-time(NULL));
  snprintf(savedText,sizeof(savedText),"予約済 %s",left);
  reserveNote=savedText;reserveUntil=stream_ticks()+4*LIVE_TPS;
 }
 ui_se(saved?SE_OK:SE_BACK);
}
static void edited(int e,time_t now){
 if(e){
  editPane.msg=e==T_OVERLAP?"ほかの予約と重なります":e==T_WRITE?"ＳＤに保存できません":"開始を未来にしてください";
 }else if(editPane.clearing){
  editPane.value=open_slot(editPane.slot,now);
  editPane.msg="予約を取り消しました";
 }else reserve_finish(true);
 ++revision;
}
/* Keep the typed date, channel and clock digits. Only reinterpret the
 * deadline. Never silently turn an unavailable TV selection into RTC. */
static void select_clock(bool tv,time_t now){
 Editor *v=&editPane.value;
 editPane.confirm=false;
 if(tv==(v->clock!=0))return;
 uint32_t tag=tv?timer_clock(now,guide_wall()):0;
 bool ok=!tv || tag;
 if(!ok)editPane.msg="放送時刻を取得できません";
 else v->clock=tag;
 if(live)log_event("TIMER_CLOCK id=%u request=%s ok=%u clock=%s offset_s=%ld wait_s=%ld",
   editPane.slot+1,tv?"TV":"RTC",ok,v->clock?"TV":"RTC",(long)timer_offset(v->clock),
   (long)(draft(v).start-now));
}
void reserve_controls(unsigned k,unsigned held,unsigned x,unsigned y){
 if(!editPane.opened)return;
 if(editPane.waiting){
  if(!timer_pending()){editPane.waiting=false;edited(timer_reply(),time(NULL));}
  return;
 }
 if(timer_near()){reserve_finish(false);return;}
 unsigned dir=held&(KEY_LEFT|KEY_RIGHT);
 if(dir){
  uint64_t tick=stream_ticks();
  if(dir!=editPane.repeatKey){editPane.repeatKey=dir;editPane.repeatAt=tick+LIVE_TPS/3;}
  else if(tick>=editPane.repeatAt){editPane.repeatAt=tick+LIVE_TPS/15;k|=dir;}
 }else editPane.repeatKey=0;
 if(!k)return;
 time_t now=time(NULL);
 unsigned tab=editPane.slot,f=editPane.fieldNo;
 int delta=0,clockChoice=(k&KEY_SELECT)?!editPane.value.clock:-1;
 if(k&KEY_TOUCH){
  if(x>=256 || y>=192)return;
  if(y<TAB_H)tab=x/64;
  else if(y>=CLOCK_Y && y<CLOCK_Y+23 && x<2*CLOCK_W)clockChoice=x<CLOCK_W;
  else if(y>=158)k|=x<83?KEY_B:x<166?KEY_X:KEY_A;
  else if(y>=ROW_Y){
   unsigned row=(y-ROW_Y)/ROW_STEP;
   if(row<4){
    f=row<=1?row:2+(row-2)*2+(x>=146);
    unsigned left=f<2 || !(f%2)?36:147,width=f<2?219:108;
    if(x>=left)delta=x<left+31?-1:x>=left+width-31?1:0;
   }
  }
 }
 if(k&KEY_B){reserve_finish(false);return;}
 ui_se(SE_BUTTON);++revision;editPane.msg=NULL;
 if(k&KEY_Y)tab=(tab+1)%TIMER_COUNT;
 Editor *v=&editPane.value;
 if(tab!=editPane.slot){
  editPane.slot=tab;*v=open_slot(tab,now);editPane.fieldNo=0;editPane.confirm=false;return;
 }
 if(clockChoice>=0){select_clock(clockChoice!=0,now);return;}
 if(k&KEY_X){
  if(!timer_item(tab).ch){editPane.msg="この枠に予約はありません";return;}
  if(!editPane.confirm){editPane.confirm=true;editPane.msg="もう一度Ｘで予約を取消";return;}
 }
 editPane.confirm=false;
 if(k&(KEY_X|KEY_A)){
  editPane.clearing=(k&KEY_X)!=0;
  Booking b=editPane.clearing?(Booking){0}:draft(v);
  if(!editPane.clearing){
   if(!midnight(now)){editPane.msg="本体時計を確認してください";return;}
   if(v->from==v->to){editPane.msg="開始と終了が同じです";return;}
  }
  int e=live?timer_submit(tab,b,now):timer_set(tab,b,now);
  if(!e && live){editPane.waiting=true;editPane.msg="予約を保存中";return;}
  edited(e,now);return;
 }
 if(k&KEY_UP)f=(f+5)%6;
 if(k&KEY_DOWN)f=(f+1)%6;
 if(k&KEY_RIGHT)delta=1;
 if(k&KEY_LEFT)delta=-1;
 if((k&(KEY_L|KEY_R)) && (f==3 || f==5))delta=k&KEY_R?10:-10;
 if(delta)adjust(v,f,delta,midnight(now+timer_offset(v->clock)));
 editPane.fieldNo=f;

}
static void reserve_menu(void){
 reserve_begin();
 unsigned prior=revision-1;
 time_t last=0;
 while(editPane.opened && pmMainLoop()){
  time_t now=time(NULL);
  if(prior!=revision || now!=last){reserve_draw();prior=revision;last=now;}
  threadWaitForVBlank();scanKeys();
  if(keysHeld()&KEY_LID)break;
  unsigned k=keysDown();
  touchPosition t={0};if(k&KEY_TOUCH)touchRead(&t);
  reserve_controls(k,keysHeld(),t.px,t.py);
 }
 editPane.opened=false;
}
