/* LCD artwork from the owner's card. These small state machines are new.
 * No card executable, game overlay or music is loaded. */

static void stamp(unsigned bank,unsigned id,int x,int y){
 if(bank>=9 || id>=72)return;
 const LCDCell *m=&art[bank][id];
 const uint16_t *src=_binary_ui_bin_start+m->offset;
 int w=m->width,h=m->height,dx=0;
 if(!w || !h)return;
 for(int n=w*h;n>0;){
  unsigned v=*src++;
  int run=1;
  if(v<32768){run=v&16383;v=(v&16384)?*src++:0;}
  n-=run;
  while(run>0){
   int size=run>w-dx?w-dx:run;
   if(v && (unsigned)y<192){
    for(int i=0;i<size;i++)if((unsigned)(x+dx+i)<256)pixels[y*256+x+dx+i]=v;
   }
   dx+=size;run-=size;
   if(dx==w){dx=0;y++;}
  }
 }
}
static void centre_stamp(unsigned bank,unsigned id,int x,int y){
 stamp(bank,id,x-art[bank][id].width/2,y);
}
enum {FIRE,FLAG,LION,JUDGE,OCTO,PARA};
typedef struct {
 unsigned id,score,loss,mode,elapsed,clock,frames,freeze,test,blink,bonus;
 int lane,guard,loot,focus,stage,other,win,who;
 int trail[5],dir[5],height[5],seq[24],len,pos,light;
 bool active,paused,over;
} Pocket;
static Pocket toy;
static unsigned gameSelect,gameB,randomSeed=5379,high[6][2];
static bool gameNoise=true;
static unsigned speedIndex;
static const unsigned char speeds[]={60,75,100,45};
static uint64_t speedNotice;
static unsigned game_period(void){
 return LIVE_TPS/(speeds[speedIndex]*3/5);
}
/* Scores live in a separate small file so 1.14 settings remain valid.
 * No filesystem I/O takes place inside any of the game state machines. */
#define SCORE_PATH LOGDIR "/GW115.DAT"
static bool scoreChanged,scoreUnknown;
static unsigned read_word(const unsigned char *p){
 return p[0]|(p[1]<<8);
}
static unsigned char score_check(const unsigned char *p){
 unsigned n=197;
 for(int i=0;i<31;i++)n=(n*13+p[i])&255;
 return n;
}
static void load_scores(void){
 unsigned char data[32];
 FILE *f=fopen(SCORE_PATH,"rb");
 if(!f){scoreUnknown=errno!=ENOENT;return;}
 bool ok=fread(data,1,32,f)==32 && fgetc(f)==EOF && !memcmp(data,"GWL1",4) && score_check(data)==data[31];
 fclose(f);scoreUnknown=!ok;
 if(!ok)return;
 gameNoise=!!data[4];gameB=data[5]&((1<<FLAG)|(1<<JUDGE));gameSelect=data[6]%6;speedIndex=(data[6]/6)%4;
 for(unsigned i=0;i<12;i++)high[i/2][i%2]=read_word(data+7+2*i)%10000;
}
static void save_scores(void){
 if(!scoreChanged || scoreUnknown || live || rec_busy())return;
 if(mkdir(LOGDIR,0777) && errno!=EEXIST)return;
 unsigned char data[32]={'G','W','L','1',gameNoise,gameB,gameSelect+6*speedIndex};
 for(unsigned i=0;i<12;i++){
  unsigned s=high[i/2][i%2];
  data[7+i*2]=s&255;data[8+i*2]=s>>8;
 }
 data[31]=score_check(data);
 FILE *f=fopen(SCORE_PATH,"wb");
 if(!f)return;
 bool ok=fwrite(data,1,32,f)==32;
 if(!fclose(f) && ok)scoreChanged=false;
}
static void gw_sound(unsigned id){
 if(gameNoise && id<31)ui_se(GW_CUE(id));
}
static unsigned gameFlash;
static uint64_t nextGame,closingGame;
static const char *const gameName[]={"FIRE","FLAGMAN","LION","JUDGE","OCTOPUS","PARACHUTE"};
static unsigned dice(unsigned n){
 randomSeed=randomSeed*1664525u+1013904223u;return (randomSeed>>8)%n;
}
static void click(unsigned n){if(gameNoise)ui_se(n);}
static void game_speed(void){
 speedIndex=(speedIndex+1)%4;
 nextGame=0;speedNotice=stream_ticks()+LIVE_TPS*7/5;
 scoreChanged=true;click(1);++revision;
}
static void speed_label(int x,int y){
 char label[24];snprintf(label,sizeof(label),"速さ %u%%",speeds[speedIndex]);
 fillbox(x,y,62,15,0x9483);mid(x+31,y+2,WHITE,label);
}
static void new_round(void){
 Pocket *p=&toy;
 p->lane=1;p->guard=1;p->pos=0;p->stage=0;p->light=0;
 p->clock=0;p->elapsed=0;p->blink=p->bonus=0;p->loot=0;p->focus=0;
 for(unsigned j=0;j<5;j++){p->trail[j]=-1;p->height[j]=0;p->dir[j]=1;}
 switch(p->id){
  case FIRE:p->trail[0]=0;break;
  case FLAG:
   if(!p->len)p->len=p->mode?1:2;
   for(int i=0;i<p->len;i++)p->seq[i]=1+dice(4);
   p->clock=17;break;
  case LION:
   p->trail[0]=2;p->height[0]=dice(3);break;
  case JUDGE:p->clock=35+dice(95);p->who=0;break;
  case OCTO:p->lane=0;p->trail[0]=1;p->trail[1]=2;p->trail[2]=0;p->trail[3]=2;p->trail[4]=1;break;
  case PARA:p->trail[0]=0;p->height[0]=dice(3);break;
 }
}
static void game_start(unsigned id){
 gameSelect=id%6;scoreChanged=true;closingGame=speedNotice=0;
 randomSeed^=(unsigned)stream_ticks();
 toy=(Pocket){.id=gameSelect,.active=true,.mode=(gameB>>gameSelect)&1,.test=27};
 gameFlash=0;
 new_round();nextGame=0;++revision;click(1);
}
static void scored(unsigned n){
 static const unsigned char points[]={12,255,8,255,2,23};
 static const unsigned char reward[]={255,255,10,255,4,25};
 unsigned old=toy.score;
 toy.score=(old+n)%10000;
 if(toy.score>high[toy.id][toy.mode]){
  high[toy.id][toy.mode]=toy.score;scoreChanged=true;
 }
 toy.blink=15;
 if(old/200!=toy.score/200 && reward[toy.id]!=255){
  toy.bonus=48;toy.loss=0;gw_sound(reward[toy.id]);
 }else gw_sound(points[toy.id]);
}
static void missed(void){
 static const unsigned char miss[]={13,26,9,18,3,24};
 ++toy.loss;toy.freeze=toy.id==PARA?86:toy.id==FLAG?63:60;
 toy.blink=0;gw_sound(miss[toy.id]);
 if(toy.id==FLAG)toy.len=0;
}
static void judge_move(int side,int action){
 Pocket *p=&toy;
 if(p->freeze || (!p->mode && side))return;
 int larger=side?p->guard>=p->lane:p->lane>=p->guard;
 int success=p->stage && (larger==(action==0));
 p->who=1+side*2+action;
 p->win=success!=side;
 if(p->win)scored(1);else ++p->loss;
 gw_sound(success?17:18);
 p->freeze=61;
}
static bool danger(int lane){
 static const int max[5]={3,3,5,4,3};
 return lane && toy.trail[lane-1]>=max[lane-1];
}
/* Four logical controls. The bezel, the actual LCD and the physical
 * keys send the same events. Frame counts below are in 1/60 second. */
static void toy_control(int n){
 Pocket *p=&toy;
 if(p->over){game_start(p->id);return;}
 if(p->paused || p->freeze || p->bonus || n<0 || n>3)return;
 p->test=0;
 switch(p->id){
  case FIRE:case PARA:
   if(n==0 && p->lane>0)--p->lane;
   if(n==1 && p->lane<2)++p->lane;
   break;
  case FLAG:
   if(p->stage!=1)break;
   if(p->seq[p->pos]!=n+1){missed();return;}
   p->light=n+1;p->focus=10;p->clock=98;gw_sound(27+n);
   if(++p->pos==p->len){
    scored(p->len);
    if(!p->mode && p->len<24)p->seq[p->len++]=1+dice(4);
    else p->seq[0]=1+dice(4);
    p->stage=0;p->pos=0;p->clock=38;p->light=0;
   }
   break;
  case LION:
   if((n==0 && p->lane>0) || (n==1 && p->lane<2) || (n==2 && p->guard>0) || (n==3 && p->guard<2))gw_sound(7);
   if(!n && p->lane>0)--p->lane;
   if(n==1 && p->lane<2)++p->lane;
   if(n==2 && p->guard>0)--p->guard;
   if(n==3 && p->guard<2)++p->guard;
   break;
  case JUDGE:judge_move(n/2,n&1);break;
  case OCTO:
   if((!n && p->lane>0) || (n==1 && p->lane<5))gw_sound(0);
   if(!n && p->lane>0){
    --p->lane;
    if(!p->lane && p->loot){scored(3+p->loot);p->loot=0;}
   }else if(n==1){
    if(p->lane<5)++p->lane;
    else if(p->loot<8){++p->loot;p->focus=10;scored(1);}
   }
   if(danger(p->lane))missed();
   else if(p->loot && p->lane==5)gw_sound(1);
   break;
 }
}
static void toy_step(void){
 Pocket *p=&toy;
 if(!p->active || p->paused || p->over)return;
 if(p->test){--p->test;return;}
 if(p->bonus){--p->bonus;++p->frames;return;}
 if(p->blink)--p->blink;
 if(p->freeze){
  ++p->frames;
  if(p->id==JUDGE && p->freeze==43)gw_sound(p->loss==9 || p->score==9?20:19);
  if(p->id==PARA && p->freeze==53)gw_sound(22);
  if(p->id==LION && p->freeze==34)gw_sound(6);
  if(!--p->freeze){
   if(p->id==JUDGE?(p->loss>=9 || p->score>=9):p->loss>=3)p->over=true;
   else new_round();
  }
  return;
 }
 ++p->frames;++p->elapsed;
 if(p->focus>0 && !--p->focus && p->id==FLAG && p->stage==1)p->light=0;
 if(p->id==JUDGE && p->stage && p->clock && p->clock%22==0)gw_sound(p->clock<=22?16:15);
 if(p->clock && --p->clock)return;
 unsigned speed=p->score<45?p->score/5:9;
 if(p->id==FLAG){
  if(p->stage){missed();return;}
  if(p->light && !p->mode){p->light=0;p->clock=10;return;}
  if(p->pos==p->len || p->mode){
   p->pos=0;p->stage=1;p->clock=p->mode?82-4*speed:125;
   p->light=p->mode?p->seq[0]:0;if(p->mode)gw_sound(26+p->light);
  }else {p->light=p->seq[p->pos++];p->clock=31-speed;gw_sound(26+p->light);}
  return;
 }
 if(p->id==JUDGE){
  if(p->stage){
   if(p->mode){p->clock=5;return;}
   judge_move(0,p->lane>=p->guard?1:0);return;
  }
  p->lane=1+dice(9);p->guard=1+dice(9);p->stage=1;
  p->clock=72-4*speed;gw_sound(14);return;
 }
 if(p->id==OCTO){
  static const int max[5]={3,3,5,4,3};
  p->clock=19-speed;
  int a=dice(5);
  for(int i=0;i<5;i++){
   if(a!=i && dice(4)>0)continue;
   p->trail[i]+=p->dir[i];
   if(p->trail[i]==max[i] || !p->trail[i])p->dir[i]*=-1;
  }
  if(danger(p->lane))missed();
  else if(!p->blink)gw_sound(0);
  return;
 }
 if(p->id==LION){
  p->clock=24-speed;
  if(!p->blink)gw_sound(5);
  if(p->score>=4 && p->trail[1]<0){
   p->trail[1]=3;p->height[1]=(p->height[0]+1)%3;p->dir[1]=-1;
  }
  for(int j=0;j<2;j++){
   if(p->trail[j]<0)continue;
   int x=p->trail[j]+p->dir[j];
   if(x<0 || x>=6){
    if(p->height[j]!=(x<0?p->lane:p->guard)){p->other=j;missed();return;}
    p->dir[j]*=-1;scored(1);x=p->trail[j]+p->dir[j];
   }
   p->trail[j]=x;
   if((x==2 || x==3) && !dice(2))p->height[j]=dice(3);
  }
  return;
 }
 bool fire=p->id==FIRE;
 p->clock=(fire?8:19)-speed/2;
 if(!p->blink)gw_sound(fire?11:21);
 bool freeSlot=true;int empty=-1;
 for(int j=0;j<4;j++){
  int x=p->trail[j],lane=p->height[j];
  if(x<0){empty=j;continue;}
  if(x<(fire?10:4))freeSlot=false;
  if(fire){
   if(x==4 || x==12 || x==18){
    if((x==4?0:x==12?1:2)!=p->lane){p->other=j;missed();return;}
    p->focus=6;
   }
   if(x>=21){p->trail[j]=-1;scored(1);}
   else ++p->trail[j];
  }else if(x>=6-lane){
   if(lane!=p->lane){p->other=j;missed();return;}
   scored(1);p->trail[j]=-1;
  }else ++p->trail[j];
 }
 if(empty>=0 && freeSlot && (p->score>=3 || p->trail[0]<0)){
  p->trail[empty]=0;p->height[empty]=dice(3);
 }
}
static void toy_lcd(unsigned id,int dx,int dy){
 const LCDCell *cell=&art[toy.id][id];
 stamp(toy.id,id,128+cell->x+dx,96+cell->y+dy);
}
static void lcd(unsigned id){toy_lcd(id,0,0);}
static void figures(unsigned zero,int score,int n,int gap,int dx){
 for(int j=0;j<n;j++){
  toy_lcd(zero+score%10,dx-j*gap,0);score/=10;
  if(!score && !toy.test)break;
 }
}
static void lcd_scene(void){
 static const unsigned bg[]={LCD_FIRE,LCD_FLAGMAN,LCD_LION,LCD_JUDGE,LCD_OCTOPUS,LCD_PARACHUTE};
 Pocket *p=&toy;
 static const unsigned lengths[]={LCD_FIRE_WORDS,LCD_FLAGMAN_WORDS,LCD_LION_WORDS,LCD_JUDGE_WORDS,LCD_OCTOPUS_WORDS,LCD_PARACHUTE_WORDS};
 static uint16_t backdrop[20736] __attribute__((aligned(4)));
 static unsigned loaded=6;
 if(loaded!=p->id){
  if(!unpack_graphics(_binary_ui_bin_start+bg[p->id],lengths[p->id],backdrop,20736))return;
  loaded=p->id;
 }
 const uint16_t *pal=backdrop;
 const uint8_t *img=(const uint8_t*)(pal+256);
 for(int i=0;i<256*160;i++)pixels[i]=pal[img[i]];
 fillbox(0,160,256,32,BLACK);
 bool all=p->test;
 switch(p->id){
  case FIRE:{
   figures(1,all?8888:p->score,4,17,0);
   lcd(23);lcd(24);lcd(25);lcd(50);
   if(all || (p->frames/10)%2 || p->blink)lcd(48);
   for(int i=0;i<3;i++)if(all || i==p->lane)toy_lcd(49,i*54,0);
   if(all){for(int i=26;i<=47;i++)lcd(i);lcd(51);lcd(52);lcd(53);}
   else for(int j=0;j<4;j++)if(p->trail[j]>=0){
    int t=p->trail[j];
    if(p->freeze && j==p->other){if((p->freeze/7)&1)lcd(51+(t==4?0:t==12?1:2));}
    else lcd(26+t);
   }
   for(unsigned j=0;j<(all?3:p->loss);j++)toy_lcd(0,-20*(int)j,0);
   break;
  }
  case FLAG:{
   figures(0,all?8888:p->score,4,18,0);
   if(all){lcd(37);for(int k=24;k<=28;k++)lcd(k);break;}
   if(p->freeze && p->freeze/8%2)lcd(37);
   else if(p->light)lcd(32+p->light);
   else lcd(45);
   if(p->light)lcd(23+p->light);
   unsigned n=p->stage && p->clock<100?p->clock/20:4;
   if(n>4)n=4;
   if(!p->freeze)lcd(32-n);
   for(unsigned j=0;j<p->loss;j++)fillbox(65+j*10,24,6,5,BLACK);
   break;
  }
  case LION:
   figures(23,all?8888:p->score,4,17,0);
   for(int i=0;i<3;i++){
    if(all || i==p->lane)toy_lcd(0,0,(i-2)*28);
    if(all || i==p->guard)toy_lcd(1,0,(i-2)*28);
    if(all)for(int j=0;j<6;j++)toy_lcd(2+j,0,(i-2)*28);
   }
   if(!all)for(int j=0;j<2;j++)if(p->trail[j]>=0){
    int x=p->trail[j],lane=p->height[j];
    if(p->freeze && j==p->other){if(p->freeze/7%2)lcd(lane==0?(x?21:20):lane==1?(x?11:9):(x?10:8));}
    else if(lane==1)lcd(12+x);
    else toy_lcd(2+x,0,(lane-2)*28);
   }
   if(all || p->loss)lcd(18);
   for(unsigned j=0;j<(all?3:p->loss);j++)toy_lcd(19,-18*(int)j,0);
   lcd(22);break;
  case JUDGE:{
   figures(0,all?88:p->score,2,18,0);figures(0,all?88:p->loss,2,18,-182);
   if(!all && !p->stage){
    lcd(43+(p->frames/8%2));lcd(36+(p->frames/8%2));
   }else{
    bool hit=p->freeze && (p->who&1),swing=p->freeze && p->freeze<56;
    unsigned beat=swing?(p->freeze/6)%2:0;
    bool awayL=swing && p->win && hit,awayR=swing && !p->win && hit;
    if(awayL)lcd(49);else lcd((swing && !p->win?47:45)+beat);
    if(awayR)lcd(42);else lcd((swing && p->win?40:38)+beat);
    if(!awayR)lcd(26+(all?8:p->lane));
    if(!awayL)toy_lcd(26+(all?8:p->guard),-81,0);
    if(!p->freeze)for(unsigned i=0;i<(all?3:1+p->clock/28) && i<3;i++)toy_lcd(25,0,i*12);
   }
   break;
  }
  case OCTO:{
   figures(35,all?8888:p->score,4,17,0);
   if(all || p->loss<2)lcd(16);
   if(all || !p->loss)lcd(17);
   lcd(45);int *t=p->trail;
   static const unsigned char arm[5][6]={
    {0,46,47,48},{0,49,50,51},{0,52,53,54,55,56},{0,58,59,60,61},{0,62,63,64}};
   static const int limits[]={3,3,5,4,3};
   for(int j=0;j<5;j++)if(all || t[j])lcd(arm[j][all?limits[j]:t[j]]);
   if(all){lcd(14);for(int i=18;i<=26;i+=2)lcd(i);}
   else if(p->freeze)lcd(32+(p->freeze/8%2));
   else if(p->lane==5)lcd(26+(p->focus>=7?4:p->focus?2:0)+(p->loot>0));
   else if(!p->lane && p->blink)lcd(14+p->blink/4%2);
   else lcd((p->lane?16+2*p->lane:14)+(p->loot>0));
   lcd(34);break;
  }
  case PARA:{
   figures(1,all?8888:p->score,4,17,0);
   lcd(23+(p->frames/6%4));
   if(all){for(int j=27;j<50;j++)lcd(j);lcd(60);}
   else{
    lcd(27+p->lane);
    for(int j=0;j<4;j++)if(p->trail[j]>=0){
     int x=p->trail[j],q=p->height[j];
     if(p->freeze && j==p->other){
      unsigned fall=86-p->freeze;
      if(fall<25)lcd(52-q);
      else{
       static const unsigned char shark[]={70,56,57,58,59,60};
       unsigned k=(fall-25)/8;
       if(k<5)lcd(53+(q+k<3?q+k:2));
       lcd(shark[k<6?k:5]);
      }
     }else lcd((q==0?30:q==1?37:43)+x);
    }
   }
   if(all || p->loss)lcd(61);
   for(unsigned j=0;j<(all?3:p->loss);j++)lcd(64-j);
   lcd(0);break;
  }
 }
}
static void game_strip(void){
 static const unsigned back[]={56,40,45,52,67,67};
 static const unsigned label[]={22,38,44,23,13,22};
 static const unsigned highlabel[]={11,13,33,12,2,11};
 static const unsigned small[]={12,14,34,13,3,12};
 unsigned id=toy.id;
 unsigned b=back[id];
 if(closingGame){
  uint64_t t=stream_ticks();
  unsigned left=t<closingGame?(unsigned)((closingGame-t)*60/LIVE_TPS):0;
  b=endBlink[id][left>=10?0:9-left];
 }
 stamp(id,b,205,160);
 if(id==FLAG || id==JUDGE || id==OCTO){
  stamp(id,id==OCTO?0:10+(id==FLAG),5,161);
 }else txt(4,161,WHITE,"START PAUSE");
 stamp(id,highlabel[id],110,162);
 unsigned score=high[id][toy.mode];
 for(int j=0;j<4;j++){stamp(id,small[id]+score%10,182-8*j,162);score/=10;}
 if(id==JUDGE)txt(5,177,YELLOW,toy.mode?"左  ↑↓       右  ＸＢ":"右    ↑たたく   ↓よける");
 else if(id==FLAG)txt(5,177,YELLOW,toy.stage?"入力 １↑ ２Ｘ ３↓ ４Ｂ":"記憶 １↑ ２Ｘ ３↓ ４Ｂ");
 else stamp(id,label[id],1,179);
}
static void game_panel(void){
 Pocket *p=&toy;
 if(!p->active){
  skin_at(BG_GAME,0,0);header("ゲーム＆ウオッチ");speed_label(194,0);shortcut(78,"遊ぶ");shortcut(115,"A / B");
  for(unsigned j=0;j<6;j++){
   bool b=gameB&(1<<j);
   unsigned num=b?(j==FLAG?27:30):9+2*j;
   if(j==gameSelect){
    static const unsigned char *const anims[]={GWMenu_10,GWMenu_11,GWMenu_12,GWMenu_13,GWMenu_14,GWMenu_15,GWMenu_17,GWMenu_19};
    num=anims[b?(j==FLAG?6:7):j][gameFlash?10-gameFlash:9];
   }
   skin_at(SK_GAME+num,6+(j%2)*96,18+(j/2)*58);
  }
  back_key();skin_at(SK_GAME+(gameNoise?3:6),203,20);return;
 }
 lcd_scene();
 if(p->over || p->paused){
  fillbox(39,62,178,42,BLACK);
  mid(128,68,YELLOW,p->paused?"一時停止":p->id==JUDGE?(p->score==9?"RIGHT WIN":"LEFT WIN"):"GAME OVER");
  mid(128,85,WHITE,p->paused?"タッチでつづき":"タッチでもう一度");
 }
 if(p->bonus && ((p->bonus/6)%2))mid(128,74,BLACK,"２００点！");
 game_strip();
 if(p->paused || (speedNotice && stream_ticks()<speedNotice))speed_label(97,42);
}
static void game_leave(void){
 bool flashed=closingGame!=0;closingGame=0;
 if(toy.active){toy.active=false;toy.over=toy.paused=false;gameFlash=10;nextGame=0;}else page=DIAL_PAGE;
 ++revision;if(!flashed)ui_se(2);
}
static void game_mode(void){
 gameFlash=10;nextGame=0;
 if(gameSelect!=FLAG && gameSelect!=JUDGE)gameSelect=FLAG;
 gameB^=1<<gameSelect;scoreChanged=true;click(1);
}
static void game_touch(unsigned x,unsigned y){
 ++revision;
 if(!toy.active){
  if(x>=194 && y<16){game_speed();return;}
  if(x>=198){
   if(y>=151)game_leave();
   else if(y>=114)game_mode();
   else if(y>=76)game_start(gameSelect);
   else if(y>=16){gameNoise=!gameNoise;scoreChanged=true;if(!gameNoise)ui_se(SE_OFF);else click(1);}
  }else if(y>=16 && y<190)game_start((y-16)/58*2+(x>=98));
  return;
 }
 if(closingGame)return;
 if(y<17 && x>=218){game_leave();return;}
 if(y>=158 && x>=203){
  closingGame=stream_ticks()+LIVE_TPS/6;nextGame=0;ui_se(SE_BACK);return;
 }
 if(toy.paused && x>=95 && x<163 && y>=40 && y<60){game_speed();return;}
 if(toy.over){game_start(toy.id);return;}
 if(toy.paused || (y<17 && x>=181) || (y>=158 && y<174 && x<100)){toy.paused=!toy.paused;nextGame=0;click(1);return;}
 if(toy.test)toy.test=0;
 if(toy.freeze || toy.bonus)return;
 if(y>=158){
  if(toy.id==JUDGE && toy.mode)toy_control(x/51<2?2+x/51:x/51-2);
  else toy_control(x/((toy.id==FLAG || toy.id==LION)?51:102));
 }else if(toy.id==FLAG)toy_control((y<86?0:2)+(x>=128));
 else if(toy.id==LION){
  int lane=y<75?0:y<105?1:2;
  if(lane!=(x<128?toy.lane:toy.guard))gw_sound(7);
  if(x<128)toy.lane=lane;else toy.guard=lane;
 }else if(toy.id==FIRE || toy.id==PARA)toy.lane=x<88?0:x<161?1:2;
 else if(toy.id==JUDGE && toy.mode)toy_control(x<128?2+(y>=84):(y>=84));
 else if(toy.id==JUDGE)toy_control(y>=84);
 else toy_control(x>=128);
}
bool game_owns_b(void){return page==FRIEND_PAGE || (page==GAMES_PAGE && toy.active);}
bool game_keys(unsigned k){
 if(page!=GAMES_PAGE)return false;
 if(!k || closingGame)return true;
 ++revision;
 if(k&KEY_Y){game_leave();return true;}
 if(k&KEY_SELECT){game_speed();return true;}
 if(!toy.active){
  if(k&(KEY_LEFT|KEY_RIGHT|KEY_UP|KEY_DOWN))click(1);
  if(k&(KEY_LEFT|KEY_RIGHT))gameSelect^=1;
  if(k&KEY_DOWN)gameSelect=(gameSelect+2)%6;
  if(k&KEY_UP)gameSelect=(gameSelect+4)%6;
  if(k&KEY_X)game_mode();
  if(k&KEY_A)game_start(gameSelect);
  if(k&KEY_B)game_leave();
  gameFlash=10;nextGame=0;
 }else if(k&KEY_START)game_touch(190,4);
 else if(toy.paused || toy.over){if(k&KEY_A)game_touch(128,96);}
 else if(toy.id==FLAG){
  if(k&KEY_UP)toy_control(0);
  if(k&KEY_X)toy_control(1);
  if(k&KEY_DOWN)toy_control(2);
  if(k&KEY_B)toy_control(3);
 }else if(toy.id==LION){
  if(k&KEY_UP)toy_control(0);
  if(k&KEY_DOWN)toy_control(1);
  if(k&(KEY_X|KEY_L))toy_control(2);
  if(k&(KEY_B|KEY_R))toy_control(3);
 }else if(toy.id==JUDGE){
  if(k&KEY_UP)toy_control(toy.mode?2:0);
  if(k&KEY_DOWN)toy_control(toy.mode?3:1);
  if(k&KEY_X)toy_control(0);
  if(k&KEY_B)toy_control(1);
 }else{
  if(k&KEY_LEFT)toy_control(0);
  if(k&(KEY_RIGHT|KEY_A))toy_control(1);
 }
 return true;
}
static bool game_tick(void){
 if(page!=GAMES_PAGE)return false;
 if(closingGame){
  uint64_t t=stream_ticks();
  if(t>=closingGame){game_leave();return true;}
  if(t<nextGame)return false;
  nextGame=t+LIVE_TPS/30;return true;
 }
 if(toy.paused || toy.over)return false;
 if(!toy.active){
  if(!gameFlash || stream_ticks()<nextGame)return false;
  gameFlash-=2;nextGame=stream_ticks()+LIVE_TPS/30;return true;
 }
 uint64_t now=stream_ticks();
 if(now<nextGame)return false;
 unsigned step=game_period(),stride=speedIndex==2?4u:3u;
 // The LCD simulation slows down independently of sound, TV and key polling.
 // Do not replay a long backlog of moves after a blocked display update.
 if(!nextGame || now-nextGame>step*3u)nextGame=now;
 unsigned old=toy.frames/stride,was=toy.freeze,first=toy.test;
 do{toy_step();nextGame+=step;}while(nextGame<=now);
 return old!=toy.frames/stride || (was==0)!=(toy.freeze==0) || (first && !toy.test) || toy.over;
}
