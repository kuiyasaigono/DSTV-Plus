#include <sys/stat.h>
static bool read_region(unsigned *area,bool *automatic){
 unsigned char buf[8];
 FILE *f=fopen(LOGDIR "/REGION.DAT","rb");
 if(!f)return false;
 bool ok=fread(buf,1,8,f)==8 && fgetc(f)==EOF && (!memcmp(buf,"TV112R",6) || !memcmp(buf,"TV113A",6) || !memcmp(buf,"TV114M",6)) &&
      buf[6]<NUM_AREAS && buf[6]+buf[7]==255;
 fclose(f);
 if(ok){*area=buf[6];*automatic=buf[5]!='M';}
 return ok;
}
static bool area_read(unsigned *area){
 autoGuide=true; /* New installations and legacy 1.12/1.13 presets default to automatic. */
 return read_region(area,&autoGuide);
}
static bool area_save(void){
 unsigned char buf[8]={'T','V','1','1','4','M',areaID,255-areaID};
 unsigned a=0;bool mode=false;
 if(autoGuide)memcpy(buf,"TV113A",6);
 struct stat check;
 if(mkdir(LOGDIR,0777) && errno!=EEXIST)return false;
 if(!stat(LOGDIR "/REGION.DAT",&check)){
  if(!read_region(&a,&mode))return false;
  if(a==areaID && mode==autoGuide)return true;
 }
 FILE *f=fopen(LOGDIR "/REGION.DAT","wb");
 if(!f)return false;
 bool ok=fwrite(buf,1,8,f)==8;
 return !fclose(f) && ok && read_region(&a,&mode) && a==areaID && mode==autoGuide;
}
static bool region_menu(void){
 bool initial=autoGuide;
 for(unsigned j=0;j<NUM_AREAS;j++)if(geographical[j]==areaID)areaChoice=j;
 area_list();
 while(pmMainLoop()){
  threadWaitForVBlank();scanKeys();
  unsigned k=keysDown();
  if(timer_near() || (keysHeld()&KEY_LID) || (k&KEY_B)){autoGuide=initial;return false;}
  if(!k)continue;
  if(k&KEY_TOUCH){
   touchPosition t;touchRead(&t);
   unsigned x=t.px,y=t.py;
   if(x>=198){
    if(y>=151){autoGuide=initial;return false;}
    if(y>=19 && y<136)k|=y<58?KEY_LEFT:y<96?KEY_RIGHT:KEY_A;
   }else if(y>=19 && y<187){
    unsigned j=areaChoice/6*6+(y-19)/28;
    if(j<NUM_AREAS)areaChoice=j;
   }
  }
  ui_se(1);
  if(k&KEY_L)autoGuide=!autoGuide;
  if(k&KEY_UP)areaChoice=areaChoice?areaChoice-1:NUM_AREAS-1;
  if(k&KEY_DOWN)areaChoice=(areaChoice+1)%NUM_AREAS;
  if(k&KEY_LEFT)areaChoice=areaChoice>=6?areaChoice-6:(NUM_AREAS-1)/6*6;
  if(k&KEY_RIGHT)areaChoice=areaChoice/6*6+6<NUM_AREAS?areaChoice/6*6+6:0;
  if(k&KEY_A){
   apply_area(geographical[areaChoice]);saveIssue=!area_save();
   return true;
  }
  area_list();
 }
 return false;
}
static void acquire(Report *r){
 page=DIAL_PAGE;live=false;pulse=transition=0;
 run_receiver(r,SCAN_AREA,!(keysHeld()&KEY_R));
 if(r->saved){cacheIssue=guide_store(areaID)<0;if(r->found){remember_visit();save_style();}}
 walked=true;rows=0;
 if(r->state==DONE)ui_se(UI_CUE(25));
 if(r->state==DONE || r->state==CANCEL)r->state=MENU;
 r->channel=selected;
 if(r->state==MENU)render(r);
}
static void intro(Report *r){
 unsigned pref=SKYTREE;
 bool known=area_read(&pref),config=!known,skip=false,force=false;
 apply_area(pref);
 scanKeys();
 unsigned launchHeld=keysHeld()&(KEY_A|KEY_TOUCH|KEY_START);
 unsigned shortcuts=keysDown()&(KEY_B|KEY_Y|KEY_X|KEY_L);
 ui_se(SE_TITLE);
 unsigned first=vblanks,shown=~0u;
 for(unsigned ticks=0;ticks<TITLE_FRAMES+12u && pmMainLoop();ticks++){
  unsigned f=vblanks-first;
  if(f>=TITLE_FRAMES)break;
  if(f!=shown){boot_frame(f);shown=f;}
  threadWaitForVBlank();scanKeys();
  unsigned k=(keysDown()|shortcuts)&~launchHeld;
  shortcuts=0;launchHeld&=keysHeld();
  if(timer_near() || (keysHeld()&KEY_LID) || (k&KEY_B)){skip=true;break;}
  if(k&KEY_Y){askReplay=true;skip=true;break;}
  if(k&KEY_X){config=true;break;}
  if(k&KEY_L){force=true;config=false;break;}
  if(k&(KEY_A|KEY_TOUCH|KEY_START))break;
 }
 ui_se(SE_OFF);
 if(!skip && config && !pmShouldReset() && !region_menu())skip=true;
 if(!skip && !pmShouldReset() && !timer_near() && (autoGuide || force))acquire(r);
 else if(!askReplay)walked=guide_recall(areaID)>0;
 r->channel=selected;
 if(r->state==MENU)render(r);
}
