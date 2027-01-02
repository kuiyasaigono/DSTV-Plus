/* Actors keep separate clocks. An elapsed-time lookup preserves the
 * NANR timing even if the receiver had to skip some display updates. */
typedef struct {
 int x,home,from,y;
 unsigned walk,travel,pose,born,until,lift;
} Viewer;
static Viewer viewers[7];
static struct {
 int held,speaker,old,px,py,ox,oy,travel,catX,catFrom,catTo,ringX,ringY;
 bool raised,rub,head,hit,walking,catVisible;
 unsigned arrive;
 unsigned sayEnd,down,lastTap,taps,next,cat,run,repair,ring,group,door;
 unsigned scene,afterCut;
 const char *line;
} room;
static unsigned yan_now(void){return (unsigned)((stream_ticks()-friendStart)/(LIVE_TPS/60));}
static int bound(int x,int a,int b){return x<a?a:x>b?b:x;}
static void yan_art(unsigned pose,unsigned t,int x,int y){
 const struct YanAct *a=&acts[pose];
 unsigned l=a->first,r=a->last;
 if(a->loop)t%=a->period;
 while(l<r){
  unsigned m=(l+r)/2;
  if(t>=poses[m].end)l=m+1;else r=m;
 }
 const struct YanPose *p=poses+l;
 draw_id(p->art,x+p->x,y+p->y,false);
}
static void pose_at(int i,unsigned pose,unsigned t,unsigned life){
 Viewer *v=viewers+i;
 v->pose=pose;v->born=t;v->until=t+(life?life:acts[pose].period);
}
static void say(int i,const char *s,unsigned t,unsigned len){
 room.line=s;room.speaker=i;room.sayEnd=t+len;
}
static void go(int i,int x,unsigned t){
 Viewer *v=viewers+i;
 v->from=v->x;v->home=bound(x,18,226);v->walk=t;
 v->travel=abs(v->home-v->x);
 if(v->travel)v->travel=10+v->travel/2;
}
static void arrange(unsigned t){
 for(int i=0;i<(int)people;i++)go(i,121+(2*i+1-(int)people)*(people<5?23:16),t);
}
static void cat_to(int x,unsigned t);
#include "talk.inc"
enum { YAN_ACTIVE,YAN_ENTRY,YAN_EXIT };
/* All entry times are in 60 Hz ticks from the Tools press. The former
 * panel stays on screen during its blink and slide. The light switch in
 * Start is cell 25, the room chime follows the initial walk. */
enum { ROOM_BASE=76, START_AT=ROOM_BASE+85, LIGHTS=START_AT+150,
       WALK_IN=LIGHTS+40, JINGLE=ROOM_BASE+336 };
static unsigned roomMode,doorSounds,leaving;
static void yan_enter(void){
 returnRoom=TOOLS_PAGE;
 friendStart=stream_ticks();words_reset();previewUntil=0;
 memset(&room,0,sizeof room);room.held=room.old=-1;
 room.catX=room.catTo=203;room.scene=sceneChanges;
 memset(littleTV,0,sizeof littleTV);
 memset(viewers,0,sizeof viewers);
 roomMode=YAN_ENTRY;doorSounds=0;
 ui_se(UI_CUE(0));
}
static void settle(unsigned t){
 room.walking=false;
 for(unsigned i=0;i<people;i++){
  Viewer *v=viewers+i;
  if(v->x<10 || v->x>246)go(i,28+29*i,t);
  if(v->until>t+300 || v->until<=t)pose_at(i,i%2?1:10,t,75+dice(140));
 }
 room.next=t+160;room.afterCut=t+145;
}
static void finish_entry(unsigned t,bool skipped){
 roomMode=YAN_ACTIVE;room.walking=!skipped;room.arrive=t;
 room.next=t+880;room.afterCut=t+815;
 for(unsigned i=0;i<people;i++){
  int x=skipped?121+(2*(int)i+1-(int)people)*(people<5?23:16):i?-(int)i*16:240;
  viewers[i]=(Viewer){.x=x,.home=x,.y=176};
  pose_at(i,i?13+i%3:6,t,skipped?130:950);
 }
 if(skipped){
  doorSounds=~0u;ui_se(SE_YAN_END);room.catVisible=true;
  for(unsigned i=0;i<people;i++)pose_at(i,1,t,95);
  settle(t);
 }
}
static void finish_exit(void){
 roomMode=YAN_ACTIVE;room.held=-1;room.raised=false;room.walking=false;
 page=returnRoom;transition=pulse=0;++revision;
}
static void leave_room(void){
 if(roomMode==YAN_EXIT){finish_exit();return;}
 ui_se(SE_YAN_END);
 if(roomMode==YAN_ENTRY){ui_se(UI_CUE(67));finish_exit();return;}
 unsigned t=yan_now();
 room.held=-1;room.raised=room.walking=false;room.sayEnd=room.repair=room.door=0;
 roomMode=YAN_EXIT;leaving=t;doorSounds=0;
 for(unsigned i=0;i<people;i++){
  viewers[i].y=176;viewers[i].lift=viewers[i].travel=0;
  pose_at(i,37,t,148);
 }
 ui_se(UI_CUE(people>1?69:68));++revision;
}
bool yan_back(void){
 if(page!=FRIEND_PAGE)return false;
 leave_room();return true;
}
static bool room_tick(void){
 if(page!=FRIEND_PAGE)return false;
 unsigned t=yan_now();
 if(roomMode==YAN_EXIT){
  if(t-leaving>=54){ui_se(UI_CUE(67));finish_exit();return true;}
  return false;
 }
 if(roomMode==YAN_ENTRY){
  static const struct {unsigned short when,cue;} effects[]={
   {20,6},{54,67},{ROOM_BASE+120,66},{ROOM_BASE+172,67},
   {LIGHTS,63},{LIGHTS+9,63},{LIGHTS+27,63}
  };
  bool change=false;
  for(unsigned i=0;i<sizeof effects/sizeof *effects;i++){
   unsigned flag=1u<<i;
   if(t>=effects[i].when && !(doorSounds&flag)){
    doorSounds|=flag;change=true;
    if(t-effects[i].when<23)ui_se(UI_CUE(effects[i].cue));
   }
  }
  if(t>=WALK_IN){finish_entry(WALK_IN,false);return true;}
  if(change)return true;
 }
 if(roomMode==YAN_ACTIVE && !(doorSounds&128) && t>=JINGLE){
  doorSounds|=128;ui_se(UI_CUE(64));
 }
 return false;
}
static void walk_in(unsigned t){
 unsigned age=t-room.arrive;
 if(age>=765){settle(t);return;}
 for(unsigned i=0;i<people;i++){
  Viewer *v=viewers+i;
  int x=240;
  unsigned pose=age<58?6:9;
  if(i){
   int pos=(int)age/3-16*(int)i;
   if(i==3)pos=(int)age/2-48;
   if(i==4)pos=(int)age/3-64;
   int end=i==3?46:i==1?218:i==2?184:i==4?115:i==5?84:146;
   pose=13+(i-1)%3;
   if(pos>=end){
    pose=i==3?9:1;pos=end;
   }
   x=pos;
  }
  v->x=v->home=x;
  if(v->until==room.arrive+950 || t>=v->until){
   v->pose=pose;v->born=room.arrive+i*6;v->until=room.arrive+950;
  }
 }
}
static void cat_to(int x,unsigned t){
 room.catVisible=true;room.catFrom=room.catX;room.catTo=bound(x,19,229);
 room.run=12+abs(room.catX-room.catTo)/3;room.cat=t;
}
static void neighbours(int i,unsigned t){
 for(int j=0;j<(int)people;j++)if(i!=j && abs(viewers[i].x-viewers[j].x)<58){
  pose_at(j,j<i?55:38,t+5+5*abs(i-j),0);
 }
}
static void everyone(unsigned t){
 unsigned id=room.group++%4;
 static const unsigned char moves[4]={64,20,66,72};
 static const char *const lines[]={"せーのっ！","おどろう！","ラララ♪","たいそうだ！"};
 for(unsigned i=0;i<people;i++){
  pose_at(i,moves[id],t+8*i,id==0?24:id==3?275:145);
  viewers[i].lift=id==0?t+8*i+18:0;
 }
 say(people/2,lines[id],t,104);cat_to(room.catX>115?26:222,t);
 ui_se(UI_CUE(65));
}
static void pick(int i,unsigned t,bool head){
 Viewer *v=viewers+i;
 unsigned old=v->pose;
 room.taps=room.old==i && t-room.lastTap<40?(room.taps+1)%5:0;
 room.old=i;room.lastTap=t;
 if(old==23 || old==24 || old==21){
  pose_at(i,22,t,0);say(i,"もう朝！？",t,76);
 }else if(room.taps>=3){
  everyone(t);return;
 }else if(room.taps==2){
  pose_at(i,63,t,77);say(i,"もう一回？",t,85);
 }else if(room.taps){
  pose_at(i,54,t,77);say(i,"わあっ！",t,80);v->lift=t+1;
 }else if(head){
  pose_at(i,37,t,94);say(i,"やっほー！",t,91);
 }else {
  pose_at(i,55,t,0);say(i,"呼んだ？",t,73);v->lift=t+1;
 }
 neighbours(i,t);ui_se(UI_CUE(65));
}
static void yan_down(int x,int y){
 unsigned t=yan_now();
 if(roomMode==YAN_EXIT){finish_exit();return;}
 if(roomMode==YAN_ENTRY){
  finish_entry(t,true);return;
 }
 if(room.walking)settle(t);
 room.held=-1;
 if(y<16){browse_line(t,x<128);return;}
 if(y>=176 && x>=222){x=223;y=103;}
 if(y>=176 && x>=187){
  cat_to(room.catX>115?45:208,t);say(speaker(),"にゃー！",t,83);ui_se(UI_CUE(63));return;
 }
 if(y>=176){
  if(x<61){
   if(people==1){say(0,"ひとりだよ",t,91);ui_se(UI_CUE(68));return;}
   --people;arrange(t);
   room.door=t+1;pose_at(people-1,37,t,110);
   say(people-1,"またね！",t,91);ui_se(UI_CUE(69));
  }else if(x<124){
   if(people==7){say(3,"満員だよ！",t,91);ui_se(UI_CUE(9));return;}
   int i=people++;
   viewers[i]=(Viewer){.x=219,.y=176};
   arrange(t);pose_at(i,37,t,148);room.door=t+1;
   say(i,"おじゃまします",t,131);ui_se(UI_CUE(66));
  }else everyone(t);
  return;
 }
 room.ring=t+1;room.ringX=x;room.ringY=y;
 if(y<76 && ((x>=98 && x<159) || x<62)){
  if(room.repair){room.repair=0;ui_se(UI_CUE(63));say(0,"なおった！",t,97);}
  else {room.hit=false;room.repair=t+1;ui_se(UI_CUE(65));say(0,"出番だ！",t,90);}
  return;
 }
 if(x>=214 && y>=74 && y<=130){
  room.door=t+1;ui_se(UI_CUE(66));
  say(people-1,"だれかな？",t,110);pose_at(people-1,4,t,0);
  cat_to(214,t);return;
 }
 if(room.catVisible && abs(x-room.catX)<17 && y>151){
  cat_to(x>=115?21:226,t);say(people/2,"にゃー！",t,94);
  for(int i=0;i<(int)people;i++)pose_at(i,i&1?12:54,t+i*5,89);
  ui_se(UI_CUE(63));return;
 }
 int best=100,who=-1;
 for(int i=0;i<(int)people;i++){
  Viewer *v=viewers+i;
  int dx=abs(x-v->x),dy=v->y-y;
  if(dx<best && dx<=18 && dy>=-6 && dy<=(v->lift?62:44)){who=i;best=dx;}
 }
 if(who>=0){
  Viewer *v=viewers+who;
  room.held=who;room.down=t;room.raised=room.rub=false;
  room.ox=room.px=x;room.oy=room.py=y;room.travel=0;
  room.head=y<v->y-18;
  v->travel=0;v->home=v->x;
  pick(who,t,room.head);
  return;
 }
 if(y<91){everyone(t);return;}
 int nearest=0;
 for(int i=1;i<(int)people;i++)
  if(abs(viewers[i].x-x)<abs(viewers[nearest].x-x))nearest=i;
 go(nearest,x,t);pose_at(nearest,37,t,134);say(nearest,"こっち？",t,86);ui_se(UI_CUE(63));
}
static void yan_move(int x,int y){
 if(room.held<0)return;
 int i=room.held;Viewer *v=viewers+i;
 unsigned t=yan_now();
 int dx=abs(x-room.px)+abs(y-room.py);
 if(dx>2){room.travel+=dx;room.px=x;room.py=y;}
 if(!room.raised && (abs(y-room.oy)>16 || abs(x-room.ox)>20 || (t-room.down>=30 && !room.rub))){
  room.raised=true;v->lift=0;v->travel=0;pose_at(i,54,t,1800);
  say(i,"空をとんでる！",t,100);ui_se(UI_CUE(12));
 }
 if(room.raised){
  v->x=bound(x,14,240);v->y=bound(y+18,53,175);
 }else if(!room.rub && room.travel>=20){
  room.rub=true;v->lift=0;pose_at(i,66,t,130);say(i,"くすぐったい♪",t,119);
  ui_se(UI_CUE(63));cat_to(v->x,t);
 }
}
static void yan_up(void){
 if(room.held<0)return;
 int i=room.held;room.held=-1;
 if(!room.raised)return;
 unsigned t=yan_now();Viewer *v=viewers+i;
 v->home=v->x;v->lift=t+1;
 int near=-1;
 for(int j=0;j<(int)people;j++)if(i!=j && abs(v->x-viewers[j].x)<27){near=j;break;}
 if(near>=0){
  arrange(t);pose_at(i,38,t,156);pose_at(near,54,t,113);
  say(i,"ハイタッチ！",t,115);
 }else if(room.catVisible && abs(v->x-room.catX)<22){
  cat_to(v->x>125?20:228,t);pose_at(i,61,t,175);say(i,"あそぼうよ",t,105);
 }else {
  pose_at(i,56,t,0);say(i,"着地！",t,76);neighbours(i,t);
 }
 room.raised=false;ui_se(UI_CUE(13));++revision;
}
static void yan_idle(int i,unsigned t){
 Viewer *v=viewers+i;
 switch(v->pose){
  case 6:pose_at(i,10,t,105);return;
  case 10:pose_at(i,21,t,0);return;
  case 21:pose_at(i,24,t,212);return;
  case 24:pose_at(i,22,t,0);return;
  case 22:case 11:case 12:pose_at(i,7,t,0);return;
  case 56:pose_at(i,59,t,86);return;
  case 59:pose_at(i,61,t,169);return;
  case 60:case 61:pose_at(i,57,t,0);return;
  case 17:pose_at(i,19,t,97);return;
  case 19:pose_at(i,18,t,0);return;
  case 64:pose_at(i,65,t,0);return;
  default:break;
 }
 static const unsigned char moods[]={1,2,3,6,20,37,38,40,41,42,54,56,62,66,72,73};
 unsigned p=moods[dice(sizeof(moods))];
 pose_at(i,p,t,p==1?143:p==73?378:acts[p].period);
}
static void yan_events(unsigned t){
 if(clipFrame){
  yan_listen(t);
  speak_topic(t,clipText.genre,clipText.minor,clipText.event);
 }else if(live){
  yan_listen(t);
  const Programme *p=station(selected)->programme;
  speak_topic(t,p->valid?p->genre:12,p->valid && p->subPlusOne?p->subPlusOne-1:16,p->valid?p->id:0);
 }else if(!room.walking && !room.repair && t>=conversation.nextTopic && room.held<0 && room.sayEnd<=t){
  quote(speaker(),casual_line(),55,t);conversation.nextTopic=t+770+dice(300);
 }
 if(room.walking)return;
 if(t>=room.next){
  room.next=t+132+dice(173);
  if(room.held<0 && room.sayEnd<=t && !room.repair){
   unsigned i=dice(people);
   if(dice(3)==0)cat_to((int)dice(208)+24,t);
   else if(dice(4)==0){go(i,18+dice(200),t);say(i,"よいしょ",t,84);}
   else if(dice(2)){arrange(t);pose_at(i,38,t,0);}
   else {pose_at(i,6,t,0);say(i,"ちょっと休憩",t,103);}
  }
 }
 if((live || clipFrame) && sceneChanges!=room.scene){
  room.scene=sceneChanges;
  if(t>=room.afterCut && room.held<0 && room.sayEnd<=t){
   int i=dice(people);
   room.afterCut=t+237+dice(130);
   unsigned old=viewers[i].pose;
   if(old==24)pose_at(i,22,t,0);
   else if(old==10 || old==59)pose_at(i,11,t,0);
   else {pose_at(i,54,t,62);viewers[i].lift=t+1;}
   if(people>1)pose_at((i+1)%people,38,t+11,0);
   if(dice(3)==0)say(i,"おおっ！",t,69);
  }
 }
}
static void room_tv(unsigned t,bool show){
 bool ok=show && (live || clipFrame) && littleTV[0][0];
 yan_art(ok?25:26,t,128,96);
 fillbox(124,16,8,16,BLACK);
 if(ok){
  for(unsigned i=0;i<18;i++)memcpy(pixels+(43+i)*256+112,littleTV[i],64);
 }
}
static void yan_set(unsigned t){
 room_tv(t,true);
 if(room.repair && t>=room.repair){
  unsigned age=t-room.repair,a=acts[49].period,b=a+acts[50].period;
  if(age<a)yan_art(49,age,118,176);
  else if(age<b){
   if(!room.hit){ui_se(UI_CUE(65));room.hit=true;}
   yan_art(27,age-a,128,96);yan_art(50,age-a,118,176);
  }else if(age<b+acts[51].period)yan_art(51,age-b,118,176);
  else {room.repair=0;ui_se(UI_CUE(63));say(0,"なおったよ！",t,96);}
 }
 unsigned door=room.door && t>=room.door?t-room.door:0;
 if(room.door && door>acts[47].period+acts[46].period){
  room.door=0;ui_se(UI_CUE(67));
 }
 if(room.door && t>=room.door){
  if(door<acts[47].period)yan_art(47,door,216,131);
  else yan_art(46,door-acts[47].period,216,131);
 }
}
static void entrance(unsigned t){
 if(t<58){
  skin_at(BG_TOOL,0,0);
  if(t<31){
   int slide=t<17?0:((int)t-17)*16;
   if(t<16)txt(8,2,WHITE,"enjoy ツール集");
   centre_skin(SK_TOOLS,98-slide,104);
   if(t>=10 || !((t/2)&1))centre_skin(SK_TOOLS+10,50-slide,163);
   if(t<17){back_key();shortcut(21,"地域");shortcut(62,"全局");shortcut(103,"番組表");}
  }
  if(t>=30){
   int x=bound(256-32*((int)t-29),0,256);
   fillbox(x,16,256-x,176,BLACK);
   if(x>=4)fillbox(x-4,16,4,176,0x94a5);
  }
  return;
 }
 fillbox(0,0,256,192,BLACK);
 if(t<ROOM_BASE+64)return;
 unsigned a=t-ROOM_BASE;
 unsigned level=a<84?(a/4-15)*2:12;
 if(t>=LIGHTS){
  unsigned f=t-LIGHTS;
  if(f<4 || (f>=9 && f<14) || f>=27)level=31;
 }
 unsigned gray=0x8000+level*1057;
 fillbox(0,16,256,160,gray);
 room_tv(t,t>=LIGHTS+27);
 yan_art(52,0,236,40);
 if(t>=START_AT)yan_art(28,t-START_AT,128,96);
 if(level<31){
  /* Before the switch, shade only the three occupied rectangles. */
  static const unsigned char bounds[][4]={{102,16,52,58},{221,21,30,41},{190,133,63,43}};
  for(int k=0;k<3;k++){
   const unsigned char *q=bounds[k];
   for(int y=q[1];y<q[1]+q[3];y++){
    uint16_t *v=pixels+256*y+q[0];
    for(unsigned j=0;j<q[2];j++)if(v[j]!=gray)v[j]=0x8000+(((v[j]&31)*level+15)/31)*1057;
   }
  }
 }
}
static void yan_actor(int i,unsigned t){
 Viewer *v=viewers+i;
 bool held=room.held==i && room.raised;
 if(!held && v->y<176)v->y=bound(v->y+8,0,176);
 unsigned pose=v->pose;unsigned age=t>=v->born?t-v->born:0;
 if(t<v->born)pose=1;
 if(!held && t>=v->until){yan_idle(i,t);pose=v->pose;age=0;}
 int y=v->y;
 if(v->travel && t>=v->walk){
  unsigned k=t-v->walk;
  if(k>=v->travel){v->x=v->home;v->travel=0;}
  else{
   v->x=v->from+(v->home-v->from)*(int)k/(int)v->travel;
   pose=13+(i%4);age=k;
  }
 }
 if(v->lift && t>=v->lift){
  int h=(int)(t-v->lift);
  if(h>=26)v->lift=0;
  else y-=h*(26-h)/9;
 }

 yan_art(pose,age,v->x,y);
 if(pose==66)yan_art(67,age,v->x,y);
 if(pose==24)yan_art(39,age,v->x-16,y);
}
/* Reuse the room's long/wide cells. The card stores at most 15 full
 * width glyphs on either row. Keep a tail pointing to the speaker. */
static void bubble(Viewer *v,unsigned t){
 const char *msg=room.line,*br=strchr(msg,'\n');
 int x=bound(v->x,18,238),y=bound(v->y-(v->lift?88:74),40,108);
 if(br || strlen(msg)>27 || (room.sayEnd==previewUntil && t<previewUntil)){
  int cx=bound(x,98,158),cy=bound(y,54,105);
  yan_art(br?29:30,0,cx,cy);
  int tx=bound(x,cx-85,cx+85);
  yan_art(x<cx?35:36,0,tx,cy+(br?30:19));
  if(br){
   char a[96];unsigned n=br-msg;
   if(n>=sizeof a)n=sizeof a-1;
   memcpy(a,msg,n);a[n]=0;
   mid(cx,cy-15,BLACK,a);mid(cx,cy+3,BLACK,br+1);
  }else mid(cx,cy-6,BLACK,msg);
 }else{
  int left=x>128;
  yan_art(left?31:32,0,x,y);
  mid(x+(left?-48:48),y-6,BLACK,msg);
 }
}
static void friend_screen(void){
 unsigned t=yan_now();
 if(roomMode==YAN_ENTRY){entrance(t);return;}
 if(roomMode==YAN_ACTIVE){
  if(room.walking)walk_in(t);
  yan_events(t);
 }
 fillbox(0,0,256,16,BLACK);fillbox(0,16,256,160,WHITE);
 fillbox(0,176,256,16,BLACK);
 yan_set(t);
 for(unsigned i=0;i<people;i++)if(viewers[i].x>=-20)yan_actor(i,t);
 unsigned age=t-room.cat;
 if(room.catVisible){
  if(room.run && age<room.run){
   room.catX=room.catFrom+(room.catTo-room.catFrom)*(int)age/(int)room.run;
   yan_art(68,age,room.catX,175);
  }else{
   room.catX=room.catTo;
   yan_art(age>366?70:69,age,room.catX,175);
  }
 }
 if(room.ring && t>=room.ring && t-room.ring<14){
  int r=3+(t-room.ring)/2;
  for(int k=-1;k<=1;k+=2){
   fillbox(room.ringX+r*k,room.ringY-1,2,3,0xa108);fillbox(room.ringX-1,room.ringY+r*k,3,2,0xa108);
  }
 }
 if(roomMode==YAN_EXIT && t-leaving<10)yan_art(53,t-leaving,236,40);
 else yan_art(52,0,236,40);
 if(room.line && t<room.sayEnd && (unsigned)room.speaker<people &&
    !(room.raised && room.held==room.speaker && viewers[room.held].y<103))
  bubble(viewers+room.speaker,t);
 if(roomMode==YAN_ACTIVE && !room.walking){
  char topLine[68];
  if(t<previewUntil){
   snprintf(topLine,sizeof topLine,"＜  純正の台詞  %03u / %u  ＞",archiveAt,NO_LINES);
  }else if(clipFrame){
   snprintf(topLine,sizeof topLine,"＜ 台詞   %s %02u:%02u   台詞 ＞",clipPaused?"一時停止":"再生",clipSeconds/60,clipSeconds%60);
  }else if(live && rec_capturing()){
   snprintf(topLine,sizeof topLine,"＜ 台詞   ●録画中  %u人   台詞 ＞",people);
  }else snprintf(topLine,sizeof topLine,"＜ 台詞   ＴＶやん %u人   台詞 ＞",people);
  mid(128,2,0xc631,topLine);
  static const int center[]={29,92,155,204,238};
  static const char *labels[]={"−１人","＋１人","みんな","猫","戸"};
  for(int i=0;i<5;i++){
   if(i)fillbox(i==1?61:i==2?124:i==3?187:222,178,1,12,0x9ce7);
   mid(center[i],178,0xe318,labels[i]);
  }
 }
}
