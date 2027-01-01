/* The touch screen remains independent of the broadcast clock. */
static unsigned noteColour=1,lineSize=1,historyAt,restMenu=6,people=5;
static int lastX=-1,lastY;
static bool drawing;
static uint64_t friendStart;
static unsigned char noteBits[144][64];
static unsigned char restTime;
static unsigned tripOffset;static bool tripList;
static void remember_visit(void){
 unsigned char bit=1u<<(areaID&7);
 if(!(visited[areaID/8]&bit)){visited[areaID/8]|=bit;styleDirty=true;}
}
typedef struct {uint16_t image[80*45],sub[57*256];unsigned height,ch;} CaptionCard;
enum { CAPTURED=8 };
static CaptionCard *book;
static unsigned collected,pageSeen;
static void keep_caption(const uint32_t *p){
 if(!book || !cc_rows() || cc_rows()>57 || pageSeen==cc_revision())return;
 pageSeen=cc_revision();
 unsigned h=cc_rows();
 if(collected){
  CaptionCard *prev=&book[(collected-1)%CAPTURED];
  if(prev->ch==target && prev->height==h && !memcmp(prev->sub,cc_pixels(),h*512))return;
 }
 CaptionCard *c=&book[collected++%CAPTURED];
 c->height=h;c->ch=target;
 memcpy(c->sub,cc_pixels(),h*512);
 const uint16_t *q=(const uint16_t*)p;
 for(unsigned y=0;y<45;y++)for(unsigned x=0;x<80;x++)
  c->image[y*80+x]=q[(24+y*16/5)*256+x*16/5]|0x8000;
 if(historyAt && historyAt<CAPTURED-1)++historyAt;
 ++revision;
}
static void book_screen(void){
 fillbox(0,0,256,192,0xf7bd);fillbox(0,0,256,16,GREEN);header("読むＴＶ");
 if(!collected){
  mid(128,68,INK,book?"まだ字幕がありません":"メモリ不足");
  mid(128,88,INK,"字幕をオンにして視聴してください");
 }else{
  CaptionCard *c=&book[(collected-1-historyAt)%CAPTURED];
  char s[48];snprintf(s,sizeof(s),"%02u ch",c->ch);
  fillbox(9,21,84,49,BLACK);
  for(unsigned y=0;y<45;y++)memcpy(pixels+(y+23)*256+11,c->image+y*80,160);
  txt(101,27,INK,s);short_name(96,47,90,INK,area_name(c->ch));
  snprintf(s,sizeof(s),"%u / %u",historyAt+1,collected>CAPTURED?CAPTURED:collected);
  mid(222,36,INK,s);
  fillbox(0,76,256,68,BLACK);
  memcpy(pixels+(76+(68-c->height)/2)*256,c->sub,c->height*512);
 }
 fillbox(0,148,256,44,0xe318);
 shared_art(SK_LOG+8,23,170);txt(43,165,INK,"前へ");
 shared_art(SK_LOG+10,119,170);txt(139,165,INK,"次へ");
 back_key();
}
#include "tvyan.inc"
void memo_release(void){
 if(page==FRIEND_PAGE)yan_up();
 drawing=false;lastX=-1;
}
static void pen_point(int x,int y){
 int r=noteColour==0?5:(int)lineSize;
 for(int i=-r;i<=r;i++)for(int j=-r;j<=r;j++){
  int u=x+j,v=y+i;
  if((unsigned)u>=256 || (unsigned)v>=144 || i*i+j*j>r*r+1)continue;
  unsigned sh=(u&3)*2;
  unsigned char *a=&noteBits[v][u>>2];
  *a=(*a&~(3u<<sh))|(noteColour<<sh);
 }
}
void memo_drag(unsigned x,unsigned y){
 if(page==FRIEND_PAGE){yan_move(x,y);return;}
 if(page!=NOTE_PAGE || !drawing || y<17 || y>=161 || x>=256){memo_release();return;}
 int a=(int)x,b=(int)y-17;
 if(lastX<0){lastX=a;lastY=b;}
 int dx=a-lastX,dy=b-lastY,n=abs(dx)>abs(dy)?abs(dx):abs(dy);
 for(int j=0;j<n;j++)pen_point(lastX+j*dx/n,lastY+j*dy/n);
 pen_point(a,b);lastX=a;lastY=b;++revision;
}
static void memo_screen(void){
 fillbox(0,0,256,192,BLACK);fillbox(0,0,256,16,GREEN);
 header(noteFreeze?"メモ　停止中":"メモ");
 if(live)txt(201,2,WHITE,noteFreeze?"ＴＶ再開":"ＴＶ停止");
 for(unsigned y=0;y<144;y++)for(unsigned x=0;x<256;x++){
  unsigned k=(noteBits[y][x/4]>>(2*(x&3)))&3;
  pixels[(17+y)*256+x]=k==2?0x805f:k?BLACK:WHITE;
 }
 for(unsigned i=0;i<3;i++){
  unsigned c=i==0?2:i==1?1:0;
  fillbox(i*39,162,38,29,noteColour==c?0x83ff:0xbdef);
  shared_art(SK_PEN+(i==0?52:i==1?56:58),19+i*39,176);
 }
 fillbox(118,162,40,29,WHITE);mid(138,170,BLACK,lineSize==1?"細":"太");
 fillbox(159,162,39,29,0xdad6);mid(179,170,INK,"消去");
 fillbox(200,162,56,29,0x813f);mid(228,170,WHITE,"モドル");
}
static void trip_screen(void){
 skin_at(BG_GUIDE,0,0);header("ＴＶの旅");back_key();
 unsigned n=0;
 for(unsigned i=0;i<NUM_AREAS;i++)if(visited[i/8]&(1u<<(i&7)))++n;
 unsigned col=theme_text();
 if(!tripList){
  static const unsigned char regionTile[]={
   1,1,1,1,1,1,1,2,3,4,5,6,7,13,14,10,8,12,9,11,17,15,16,19,20,18,23,21,24,22,
   30,26,29,28,27,25,36,39,37,38,32,34,33,31,35,40,43,46,45,41,44,42,47};
  shared_art(SK_TRIP+5,97,95);
  for(unsigned i=0;i<NUM_AREAS;i++)if(visited[i/8]&(1u<<(i&7))){
   unsigned k=0;while(k<53 && strcmp(localities[k].pref,localities[i].pref))++k;
   if(k<53){unsigned j=regionTile[k]-1;shared_art(SK_TRIP+56+j,mapXY[j][0],mapXY[j][1]);}
  }
  fillbox(1,172,192,18,BLACK);
  mid(97,175,WHITE,localities[areaID].name);
 }else{
  unsigned idx=0;
  for(unsigned i=0;i<NUM_AREAS;i++){
   unsigned j=geographical[i];
   if(!(visited[j/8]&(1u<<(j&7))))continue;
   if(idx>=tripOffset && idx<tripOffset+8){
    int y=26+(idx-tripOffset)*20;
    txt(7,y,col,localities[j].pref);
    short_name(73,y,117,col,localities[j].name);
   }
   ++idx;
  }
  if(!idx)mid(97,91,col,"視聴した地域を記録します");
 }
 char s[32];snprintf(s,sizeof(s),"%u / 77",n);
 fillbox(199,20,56,34,BLACK);mid(227,22,WHITE,"受信地");mid(227,39,MINT,s);
 shortcut(59,tripList?"地図":"一覧");
 if(tripList && n>8)shortcut(98,"次へ");
}
static void rest_screen(void){
 fillbox(0,0,256,192,BLACK);fillbox(0,0,256,16,GREEN);header("ツボＴＶ");
 if(restMenu>=6){shared_art(SK_REST+1,128,104);return;}
 back_key();
 static const char *const topics[]={"つかれ目","頭痛","眠い／眠れない","イライラ","のりもの酔い","急な下痢"};
 mid(100,28,WHITE,topics[restMenu]);
 unsigned phase=((unsigned)(stream_ticks()/(LIVE_TPS/3))+restTime)%24;
 shared_art(SK_FIGURE+(restMenu<3?74:79+phase/8),100,95);
 mid(100,151,MINT,"少し休憩しませんか");
 mid(100,171,WHITE,"画面をタッチして一覧へ");
}
static void panel_return(void){
 noteFreeze=false;memo_release();unfold=false;
 if(page==DESIGN_PAGE || page==PICTURE_PAGE || page==SOUND_PAGE || page==GUIDESET_PAGE)page=CONFIG_PAGE;
 else if(page==REST_PAGE && restMenu<6)restMenu=6;
 else if(page==BOOK_PAGE || page==FRIEND_PAGE || page==REST_PAGE || page==NOTE_PAGE || page==TRIP_PAGE)page=TOOLS_PAGE;
 else page=DIAL_PAGE;
}
static void draw_video(void){
 skin_at(BG_VIEW,0,0);header("映像");back_key();
 skin_at(SK_VIDEO+4,5,17);skin_at(SK_VIDEO+14,5,89);skin_at(SK_VIDEO+24,5,132);
 for(unsigned j=0;j<3;j++){
  unsigned id=j==0?5:j==1?9:12;
  skin_at(SK_VIDEO+id+(j!=intensity),32+51*j,25);
 }
 skin_at(SK_VIDEO+(enlarge?16:15),32,94);
 skin_at(SK_VIDEO+(enlarge?18:19),111,94);
 skin_at(SK_VIDEO+25+brightness,79+33*brightness,147);
 shortcut(21,"標準");shortcut(62,"明るさ");
 fillbox(200,104,54,39,BLACK);mid(227,108,WHITE,"表示");mid(227,126,MINT,enlarge?"拡大":"標準");
}
static void draw_audio(const LiveView *v){
 skin_at(BG_SOUND,0,0);header("音声");back_key();
 skin_at(SK_SOUND+3,5,19);
 skin_at(SK_SOUND+(outputBoost?4:6),36,27);
 skin_at(SK_SOUND+(outputBoost?9:7),111,27);
 skin_at(SK_SOUND+17,5,91);
 bool silent=v && v->muted;
 skin_at(SK_SOUND+(silent?18:19),36,111);skin_at(SK_SOUND+(silent?21:20),72,111);
 skin_at(SK_SOUND+(!soundEffects?22:23),115,111);skin_at(SK_SOUND+(!soundEffects?25:24),151,111);
 fillbox(5,142,187,46,0xe739);fillbox(6,143,185,44,0xf7be);
 txt(12,159,BLACK,"音量");
 if(v){
  for(unsigned i=0;i<8;i++)fillbox(49+17*i,157,14,17,i<v->gain && !silent?GREEN:0xc631);
 }else mid(112,160,INK,"視聴中に調整");
 shortcut(21,"＋");shortcut(62,"−");shortcut(103,"詳細");
}
static void extra_panel(const LiveView *v){
 switch(page){
  case CONFIG_PAGE:
   skin_at(BG_SET,0,0);header("設定");centre_skin(SK_OPTIONS,98,104);back_key();
   shortcut(21,"詳細");shortcut(62,"地域");shortcut(103,"全局");break;
  case DESIGN_PAGE:{
   static const char *const names[]={"緑の思い出","秋のトキメキ","冷静グレー","いつも浜辺で"};
   skin_at(BG_THEME,0,0);header(names[design]);back_key();
   centre_skin(SK_THEMES+11,98,104);shortcut(25,"配置");
   fillbox(199,67,56,21,BLACK);mid(227,72,MINT,extended?"拡張":"標準");
   int x=50+(design&1)*96,y=52+(design/2)*89;
   centre_skin(SK_THEMES+12,x,y);
   if(pulse && (pulse&1))centre_skin(SK_THEMES+4+2*design,x,y+9);
   break;
  }
  case TOOLS_PAGE:
   skin_at(BG_TOOL,0,0);txt(8,2,WHITE,"enjoy ツール集");centre_skin(SK_TOOLS,98,104);back_key();
   shortcut(21,"地域");shortcut(62,"全局");shortcut(103,"番組表");break;
  case GUIDESET_PAGE:
   skin_at(BG_GUIDE,0,0);header("チャンネル設定");
   mid(98,32,theme_text(),localities[areaID].name);
   for(unsigned i=0;i<12;i++){
    unsigned k=i+1,ch=key_to_channel(k);
    int x=5+(i%2)*95,y=52+(i/2)*22;
    fillbox(x,y,92,20,ch==selected?GREEN:0xf39c);
    char key[6];snprintf(key,sizeof(key),"%2u",k);
    txt(x+2,y+5,ch==selected?WHITE:INK,key);
    if(ch && *area_name(ch))short_name(x+18,y+5,71,ch==selected?WHITE:INK,area_name(ch));
    else {
     if(ch)snprintf(key,sizeof(key),"%uch",ch%100);else strcpy(key,"--");
     mid(x+53,y+5,ch==selected?WHITE:INK,key);
    }
   }
   shortcut(21,"地域");shortcut(62,"全局");shortcut(103,"検索");back_key();break;
  case PICTURE_PAGE:draw_video();break;
  case SOUND_PAGE:draw_audio(v);break;
  case BOOK_PAGE:book_screen();break;
  case NOTE_PAGE:memo_screen();break;
  case TRIP_PAGE:trip_screen();break;
  case REST_PAGE:rest_screen();break;
  case FRIEND_PAGE:friend_screen();break;
 }
}
static void assign(unsigned k,unsigned ch);
static unsigned extra_touch(unsigned x,unsigned y){
 bool side=x>=198;
 if(page==NOTE_PAGE){
  if(y<17){if(live)noteFreeze=!noteFreeze;return 0;}
  if(y<161){drawing=true;lastX=-1;memo_drag(x,y);return 0;}
  if(x<117)noteColour=2-x/39;
  else if(x<158)lineSize=lineSize==1?3:1;
  else if(x<198)memset(noteBits,0,sizeof(noteBits));
  return 0;
 }
 if(y<16)return 0;
 if(page==BOOK_PAGE){
  if(y>=145 && x<98 && historyAt+1<collected && historyAt+1<CAPTURED)++historyAt;
  if(y>=145 && x>=98 && x<198 && historyAt)--historyAt;
  return 0;
 }
 if(page==REST_PAGE){
  if(side && y<65){panel_return();return 0;}
  if(restMenu<6)restMenu=6;
  else if(!side && y>=35 && y<185)restMenu=(y-35)/50*2+(x>=98);
  ++restTime;return 0;
 }
 if(page==TRIP_PAGE){
  if(side && y>=56 && y<97){tripList=!tripList;tripOffset=0;}
  else if(tripList && side && y>=97){
   unsigned n=0;for(unsigned i=0;i<NUM_AREAS;i++)n+=!!(visited[i/8]&(1u<<(i&7)));
   tripOffset=tripOffset+8>=n?0:tripOffset+8;
  }
  return 0;
 }
 if(page==FRIEND_PAGE){yan_down(x,y);return 0;}
 if(page==DESIGN_PAGE){
  if(!side){design=(x>=98)+2*(y>=104);styleDirty=true;}
  else if(y<90){extended=!extended;unfold=false;styleDirty=true;}
  return 0;
 }
 if(page==PICTURE_PAGE){
  if(side){
   if(y<59)intensity=enlarge=0,brightness=2;
   else if(y<100)brightness=(brightness+1)%3;
   else return 0;
  }else if(y<88){if(x<30)return 0;intensity=x<83?0:x<134?1:2;}
  else if(y<132)enlarge=x>=108;
  else brightness=x<112?0:x<145?1:2;
  styleDirty=true;video_table();return 0;
 }
 if(page==SOUND_PAGE){
  if(side){
   if(y>=100){page=SET_PAGE;return 0;}
   return live?(y<59?KEYLOUD:KEYSOFT):0;
  }
  if(y<91){outputBoost=x>=110;speaker_profile(outputBoost);styleDirty=true;}
  else if(y<142){
   if(x<110)return live?KEYMUTE:0;
   soundEffects=x>=149;styleDirty=true;
  }else if(live)return x>=110?KEYLOUD:KEYSOFT;
  return 0;
 }
 if(side){
  if(page==CONFIG_PAGE && y<60){page=SET_PAGE;return 0;}
  if(page==TOOLS_PAGE && y>=100){page=GRID_PAGE;rows=0;return 0;}
  if(rec_busy())return 0;
  if(page==GUIDESET_PAGE && y>=100){autosearch=true;return KEYSTOP;}
  if(y<(page==CONFIG_PAGE?100:60))askArea=true;else askWalk=true;
  return KEYSTOP;
 }
 if(page==GUIDESET_PAGE){
  if(y>=52 && y<184){unsigned k=1+(y-52)/22*2+(x>=99);assign(k,key_to_channel(k));}
  return 0;
 }
 if(page==CONFIG_PAGE){
  page=y<109?GUIDESET_PAGE:x<67?PICTURE_PAGE:x<130?SOUND_PAGE:DESIGN_PAGE;return 0;
 }
 if(page==TOOLS_PAGE){
  if(y<18 || y>189)return 0;
  unsigned k=(y-18)/58*2+(x>=98);
  static const unsigned tools[]={BOOK_PAGE,NOTE_PAGE,TRIP_PAGE,REST_PAGE,FRIEND_PAGE,GAMES_PAGE};
  page=tools[k];historyAt=tripOffset=0;tripList=false;restMenu=6;
  if(page==FRIEND_PAGE)yan_enter();
  noteFreeze=false;toy.active=false;
 }
 return 0;
}
