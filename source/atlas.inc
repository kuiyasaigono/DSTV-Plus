/* Colour tiles from the user's four menu designs. A single bank is
 * unpacked before polling the card. No file reads while watching TV. */
#include <errno.h>

static uint16_t *tiles,*pictureLut;
static unsigned design,brightness=2,intensity,enlarge;
static bool dusk,styleDirty,noteFreeze,outputBoost,extended,unfold;
static unsigned char visited[10];
static bool unpack_graphics(const uint16_t *p,unsigned lenWords,uint16_t *dest,unsigned total){
 const uint16_t *end=p+lenWords;
 unsigned n=0;
 while(p<end){
  unsigned code=*p++,len=code&32767u;
  if(!len || len>total-n)return false;
  if(code&32768u){
   if(p>=end || !*p || *p>n)return false;
   unsigned back=*p++;
   for(unsigned j=0;j<len;j++,n++)dest[n]=dest[n-back];
  }else{
   if((unsigned)(end-p)<len)return false;
   memcpy(dest+n,p,len*2);n+=len;p+=len;
  }
 }
 return n==total;
}
static bool atlas_start(void){
 if(tiles)return true;
 tiles=malloc(SK_RAM);
 return tiles && unpack_graphics(_binary_ui_bin_start+SK_PACK,SK_PACK_WORDS,tiles,SK_RAM/2);
}
static unsigned skin_id(unsigned slot){
 if(design==3 && dusk){
  if(slot==SK_DIAL)slot=SK_DUSK;
  if(slot>=BG_SET && slot<=BG_SOUND)return tileID[SK_NIGHT+slot-BG_SET];
 }
 return tileID[design*SK_STRIDE+slot];
}
static void draw_id(unsigned id,int x,int y,bool centre){
 if(!id || !tiles)return;
 const uint16_t *data=tiles+pictureOffset[id];
 int w=data[0],h=data[1];
 if(centre){x-=w/2;y-=h/2;}
 data+=2;
 if(w==256 && h==192 && !x && !y){
  for(unsigned j=0;j<24;j++)for(unsigned i=0;i<32;i++){
   const uint32_t *in=(const uint32_t*)(tiles+64*(*data++));
   uint32_t *to=(uint32_t*)(pixels+j*2048+i*8);
   for(int r=0;r<8;r++,to+=128,in+=4){to[0]=in[0];to[1]=in[1];to[2]=in[2];to[3]=in[3];}
  }
  return;
 }
 for(int j=0;j<h;j+=8)for(int i=0;i<w;i+=8){
  const uint16_t *in=tiles+64*(*data++);
  int sx=x+i,sy=y+j;
  for(int r=0;r<8;r++,in+=8){
   if((unsigned)(sy+r)>=192)continue;
   uint16_t *to=pixels+(sy+r)*256;
   for(int q=0;q<8;q++)if(in[q] && (unsigned)(sx+q)<256)to[sx+q]=in[q];
  }
 }
}
static void skin_at(unsigned slot,int x,int y){draw_id(skin_id(slot),x,y,false);}
static void centre_skin(unsigned slot,int x,int y){draw_id(skin_id(slot),x,y,true);}
static void shared_art(unsigned slot,int x,int y){draw_id(tileID[slot],x,y,true);}
static unsigned theme_text(void){
 static const unsigned col[]={INK,0x8cc9,WHITE,0x8000};
 return design==3 && dusk?WHITE:col[design];
}
static void shortcut(int y,const char *name){
 centre_skin(SK_BUTTON,227,y+17);
 unsigned fg=design==1?0x83bc:design==3?0xaca1:design==2?0x8000:INK;
 mid(227,y+11,fg,name);
}
static void back_key(void){centre_skin(SK_OPTIONS+1,227,173);}
static unsigned buttonInk(void){
 static const unsigned colours[]={INK,0x83bc,0x8000,0xaca1};
 return colours[design];
}
static void keycap(int x,int y,int w,int h,const char *label){
 /* Nine-slice the original 52-by-34 key. Keep its edges at DS scale. */
 const uint16_t *src=tiles+pictureOffset[skin_id(SK_BUTTON)]+2;
 unsigned char idx[100];
 if(w>100 || w<12 || h<12 || x<0 || y<0 || x+w>256 || y+h>192)return;
 for(int i=0;i<w;i++)idx[i]=i<6?i:i>=w-6?52-w+i:6+(i-6)*40/(w-12);
 for(int j=0;j<h;j++){
  int v=j<6?j:j>=h-6?34-h+j:6+(j-6)*22/(h-12);
  const uint16_t *row=src+7*(v/8);
  uint16_t *to=pixels+256*(y+j)+x;
  for(int i=0;i<w;i++){
   unsigned u=idx[i],val=tiles[row[u/8]*64+(v&7)*8+(u&7)];
   if(val)to[i]=val;
  }
 }
 if(label)mid(x+w/2,y+(h-11)/2,buttonInk(),label);
}
static void list_panel(bool region){
 skin_at(BG_GUIDE,0,0);
 if(design)fillbox(4,19,189,168,0xf79c);
 shortcut(20,region?"前へ":"▲");shortcut(59,region?"次へ":"▼");shortcut(98,"決定");back_key();
}
static unsigned tint(unsigned p){
 int a=p&31,b=(p>>5)&31,c=(p>>10)&31,light=(a+2*b+c+2)>>2;
 int sat=intensity==1?12:intensity==2?5:8;
 int delta=brightness==0?-8:brightness==1?-4:0;
 int rgb[3]={a,b,c};
 unsigned value=0x8000;
 for(int i=0;i<3;i++){
  int v=light+((rgb[i]-light)*sat)/8+delta;
  value|=(unsigned)(v<0?0:v>31?31:v)<<(i*5);
 }
 return value;
}
static void video_table(void){
 if(!intensity && brightness==2)return;
 if(!pictureLut)pictureLut=malloc(65536);
 if(!pictureLut){intensity=0;brightness=2;return;}
 for(unsigned i=0;i<32768;i++)pictureLut[i]=tint(i);
}
static void display_style(volatile uint32_t *to,const uint32_t *input){
 const uint16_t *src=(const uint16_t*)input;
 bool filter=pictureLut && (intensity || brightness!=2);
 for(unsigned y=0;y<192;y++){
  const uint16_t *row=src+256*(enlarge?24+3*y/4:y);
  for(unsigned x=0;x<256;x+=2){
   unsigned a=row[enlarge?32+3*x/4:x],b=row[enlarge?32+3*(x+1)/4:x+1];
   if(filter){a=pictureLut[a&32767];b=pictureLut[b&32767];}
   *to++=a|(b<<16)|0x80008000u;
  }
 }
}
#define STYLE_PATH LOGDIR "/PANEL114.DAT"
static unsigned char style_sum(const unsigned char *p){
 unsigned char k=0x7e;
 for(int i=0;i<23;i++)k=(unsigned char)(k*17+p[i]);
 return k;
}
static void read_style(void){
 unsigned char b[24];
 FILE *f=fopen(STYLE_PATH,"rb");if(!f)return;
 bool ok=fread(b,1,24,f)==24 && fgetc(f)==EOF && !memcmp(b,"TV114U",6) && b[23]==style_sum(b);
 fclose(f);
 if(!ok || b[6]>3 || b[7]>2 || b[8]>2 || b[9]>1)return;
 design=b[6];intensity=b[7];brightness=b[8];enlarge=b[9];
 soundEffects=!!b[10];extended=!!b[12];outputBoost=!!b[11];speaker_profile(outputBoost);memcpy(visited,b+13,10);video_table();
}
static void save_style(void){
 if(!styleDirty)return;
 if(mkdir(LOGDIR,0777) && errno!=EEXIST)return;
 unsigned char b[24]={'T','V','1','1','4','U',design,intensity,brightness,enlarge,soundEffects,outputBoost,extended};
 memcpy(b+13,visited,10);b[23]=style_sum(b);
 FILE *f=fopen(STYLE_PATH,"rb");
 if(f){char old[6];bool known=fread(old,1,6,f)==6 && !memcmp(old,"TV114U",6);fclose(f);if(!known)return;}
 f=fopen(STYLE_PATH,"wb");if(!f)return;
 bool ok=fwrite(b,1,24,f)==24;
 if(!fclose(f) && ok)styleDirty=false;
}
