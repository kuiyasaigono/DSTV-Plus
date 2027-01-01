
static unsigned areaID=SKYTREE,areaChoice;
static bool askArea,walked,saveIssue,cacheIssue,autoGuide=true;

static uint64_t nextPulse;
static const char *area_name(unsigned ch){
 if(ch)for(unsigned k=1;k<=12;k++)
  if(localities[areaID].ch[k]==ch)return localities[areaID].labels[k];
 return "";
}
static void short_name(int x,int y,int width,unsigned col,const char *name){
 const char *p=name;
 int w=0;
 while(*p){
  int size=glyph(&p)<96?6:12;
  if(w+size>width)break;
  w+=size;
 }
 x+=(width-w)/2;
 while(w>0 && *name){
  unsigned id=glyph(&name);
  x=letter(x,y,id,col);w-=id<96?6:12;
 }
}
static void apply_area(unsigned i){
 areaID=i<NUM_AREAS?i:SKYTREE;
 const LocalArea *a=&localities[areaID];
 guide_area(a->ch);
 for(unsigned j=0;j<NUM_AREAS;j++)if(geographical[j]==areaID)areaChoice=j;
 for(unsigned j=1;j<=12;j++)if(a->ch[j]){selected=target=a->ch[j];break;}
 walked=false;page=DIAL_PAGE;rows=0;offset=0;guide_enable(true);
}
static void area_list(void){
 menu_page();
 const LocalArea *a=localities+geographical[areaChoice];
 fillbox(0,0,256,192,BLACK);
 centre_stamp(7,22,128,9);
 mid(128,89,MINT,"受信地域を選んでください");
 mid(128,111,WHITE,a->name);
 mid(128,137,WHITE,"Ａ 決定    Ｂ 戻る");
 mid(128,156,MINT,autoGuide?"Ｌ 全局の自動取得　オン":"Ｌ 全局の自動取得　オフ");
 mid(128,173,WHITE,"Ｌで切替　決定で保存");
 publish(top);
 list_panel(true);
 char line[48];
 snprintf(line,sizeof(line),"受信地域   %u / 13",areaChoice/6+1);header(line);
 for(unsigned j=0;j<6;j++){
  unsigned i=areaChoice/6*6+j;
  if(i>=NUM_AREAS)break;
  a=localities+geographical[i];
  unsigned col=i==areaChoice?WHITE:INK;
  int y=19+j*28;
  if(i==areaChoice)fillbox(4,y,189,27,GREEN);
  else fillbox(4,y+26,189,1,GRAY);
  txt(9,y+8,col,a->pref);txt(77,y+8,col,a->name);
 }
 publish(bottom);
}
static void guide_total(unsigned *count,unsigned *now,unsigned *next){
 *count=*now=*next=0;
 for(unsigned k=1;k<=12;k++){
  unsigned c=key_to_channel(k);
  if(!c)continue;
  unsigned part=guide_parts(c);
  ++*count;*now+=part&1;*next+=part>>1;
 }
}
void area_progress(unsigned pass,unsigned index,unsigned count,unsigned ch,unsigned seconds,unsigned ready){
 char text[80];
 menu_page();
 fillbox(0,0,256,192,BLACK);
 mid(128,11,MINT,localities[areaID].name);
 unsigned frame=(unsigned)(stream_ticks()/(LIVE_TPS/8));
 centre_stamp(7,frame%10<7?22:23+frame%4,128,28);
 mid(128,105,WHITE,pass==1?"番組表を受信中":"未取得の局をもう一度受信中");
 snprintf(text,sizeof(text),"%s  %02uch    %u 秒",area_name(ch),ch,seconds);
 mid(128,123,YELLOW,text);
 fillbox(25,143,206,6,INK);
 fillbox(25,143,count?206*(pass==1?index:ready)/count:0,6,MINT);
 snprintf(text,sizeof(text),"取得済み %u / %u局    Ｂ 中止",ready,count);
 mid(128,156,WHITE,text);
 mid(128,175,MINT,pass==2?"Ａ 再取得を終了":area_first_only()?"全局を１周したら終了":"Ａ １周だけ取得");
 publish(top);
 unsigned old=page;
 page=GRID_PAGE;rows=chosen(ch)>6;show_epg(ch);page=old;
 fillbox(198,16,58,176,BLACK);
 for(int i=0;i<5;i++)fillbox(204+i*9,116-i*10,7,10+i*10,((frame/2)%6)>(unsigned)i?MINT:INK);
 mid(227,140,WHITE,"受信中");mid(227,160,MINT,"Ｂ中止");
 publish(bottom);
}
/* Title NARC coordinates are registration points. The card has a
 * non-looping 79-tick fade and an 85-tick stage with 3 noise cells. */
static void title_cell(unsigned id,int x,int y){
 const LCDCell *a=art[7]+id;stamp(7,id,x+a->x,y+a->y);
}
#define FRAME_AT(seq,t) (seq[(t)%sizeof(seq)])
static void snow(unsigned frame){
 const uint16_t *lut=_binary_ui_bin_start+SNOW;
 const uint8_t *p=(const uint8_t*)(lut+16)+FRAME_AT(Title_04,frame)*256*112/2;
 uint16_t *q=pixels+40*256;
 for(unsigned i=0;i<256*112/2;i++){
  unsigned v=*p++;*q++=lut[v&15];*q++=lut[v>>4];
 }
}
void boot_frame(unsigned frame){
 menu_page();fillbox(0,0,256,192,BLACK);
 if(frame<sizeof(Title_05)){
  title_cell(Title_05[frame],203,69);
  title_cell(Title_06[frame],204,131);
  title_cell(Title_07[frame],181,115);
 }else{
  unsigned t=frame-sizeof(Title_05);
  snow(t);
  title_cell(FRAME_AT(Title_00,t),203,69);
  title_cell(FRAME_AT(Title_01,t),204,131);
  title_cell(FRAME_AT(Title_02,t),59,92);
  title_cell(FRAME_AT(Title_03,t),181,115);
 }
 publish(top);
 fillbox(0,0,256,192,BLACK);
 title_cell(FRAME_AT(Title_08,frame),128,95);
 mid(128,126,WHITE,localities[areaID].name);
 mid(128,146,MINT,"Ａ 進む   Ｘ 地域   Ｙ 再生");
 mid(128,165,WHITE,autoGuide?"番組表を自動取得   Ｂ 省略":"Ｌ 全局取得   Ｂ スキップ");
 mid(128,11,GRAY,"DSTV+ 1.21    公開版");
 publish(bottom);
}
static void game_help(void){
 char s[60];
 fillbox(0,0,256,192,BLACK);
 centre_stamp(7,22,128,7);
 snprintf(s,sizeof(s),"%s %c    HI %03u",gameName[gameSelect],gameB&(1<<gameSelect)?'B':'A',high[gameSelect][(gameB>>gameSelect)&1]);
 mid(128,86,YELLOW,s);
 static const char *const help[]={"３回受け止めて救急車へ","旗の順番を覚えて押そう","左右の飼育員で逃走を防ごう","右が同点以上なら打つ","宝を取り船まで持ち帰ろう","ボートを動かし着水前に救助"};
 mid(128,111,WHITE,gameSelect==FLAG && (gameB&2)?"上がった旗をすぐに押そう":help[gameSelect]);
 mid(128,134,MINT,toy.active?"START 一時停止   Ｙ 戻る":"タッチで開始   Ｘ Ａ／Ｂ");
 mid(128,154,WHITE,toy.active?"画面にタッチしても遊べます":"モドルでリモコンへ");
 snprintf(s,sizeof(s),"SELECT 速さ %u%%　　個人用",speeds[speedIndex]);
 mid(128,174,WHITE,s);
 publish(top);
}
/* Soft page reveal, key depression and spring-back. The time source is
 * shared with PCM and the draw never sleeps or retunes the card. */
static bool room_tick(void);
static uint64_t toolReveal;
static bool motion_tick(void){
 if(toolReveal && (page!=TOOLS_PAGE || stream_ticks()>=toolReveal)){
  if(page==TOOLS_PAGE)ui_se(UI_CUE(4));
  toolReveal=0;
 }
 if(room_tick())return true;
 if(!transition && game_tick())return true;
 if(page==DIAL_PAGE && cursor.dest){
  if(cursor_time()>=15)cursor.dest=0;
  return true;
 }
 static uint64_t controls;
 uint64_t at=stream_ticks();
 if((page==FRIEND_PAGE || page==DIAL_PAGE || page==REST_PAGE) && at>=controls && !pulse && !transition){
  controls=at+LIVE_TPS/(page==FRIEND_PAGE?24:page==REST_PAGE?3:design?8:2);
  return true;
 }
 if(!pulse && !transition)return false;
 uint64_t t=stream_ticks();
 if(t<nextPulse)return false;
 nextPulse=t+LIVE_TPS/30;
 if(pulse)--pulse;
 if(transition)--transition;
 return true;
}
static void pulse_key(unsigned x,unsigned y){
 pressedX=x;pressedY=y;pulse=5;nextPulse=stream_ticks()+LIVE_TPS/30;
}
static void animate_panel(unsigned ch){
 if(page==GAMES_PAGE)return;
 if(pulse && page==DIAL_PAGE && pressedX>=198 && pressedY>=43 && pressedY<81 && (pulse&1))
  centre_skin(SK_PRESS+cc_position(),227,61);
 if(pulse && page==DIAL_PAGE && pressedX<198 && pressedY>=16 && chosen(ch) && (pulse&1) &&
    !(live && cc_position()==CC_LOWER && cc_rows() && chosen(ch)>6)){
  unsigned k=chosen(ch)-1;
  centre_skin(SK_POINTER,33+(k%3)*63,38+(k/3)*44);
 }
 if(transition){
  int shift=transition>=4?0:transition*transition*3;
  if(!shift)return;
  for(int j=16;j<192;j++){
   uint16_t *row=pixels+j*256;
   memmove(row+shift,row,(256-shift)*2);
   for(int i=0;i<shift;i++)row[i]=BLACK;
  }
 }
}
