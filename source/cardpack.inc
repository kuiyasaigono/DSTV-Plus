/* Startup-only loader for the public build. No ROM or SD pointers in the file.
 * All allocations and array sizes come from the build, not the card pack.
 * No card commands are sent until the SD pack has passed all checks. */
#ifndef PRIVATE_PACK_PATH
#define PRIVATE_PACK_PATH "sd:/DSTV/AV117.BIN"
#endif

static uint32_t packTable[256];
static uint32_t pack_crc(uint32_t crc,const uint8_t *s,size_t n){
 while(n--)crc=packTable[(crc^*s++)&255]^(crc>>8);
 return crc;
}
static uint32_t pack_u32(const uint8_t *s){
 return s[0]|s[1]<<8|s[2]<<16|((uint32_t)s[3]<<24);
}
enum PackStatus { PACK_OK, PACK_NOT_FOUND, PACK_READ, PACK_VERSION, PACK_DAMAGED, PACK_SOURCE };
static enum PackStatus read_pack(void){
 FILE *f=fopen(PRIVATE_PACK_PATH,"rb");
 if(!f)return PACK_NOT_FOUND;
 uint8_t h[16];
 enum PackStatus result=PACK_READ;
 if(fread(h,1,sizeof h,f)!=sizeof h)goto end;
 if(memcmp(h,"DSTV117\0",8) || pack_u32(h+8)!=PACK_SIZE){result=PACK_VERSION;goto end;}
 for(unsigned i=0;i<256;i++){
  uint32_t r=i;
  for(unsigned j=0;j<8;j++)r=(r>>1)^(r&1?0xedb88320u:0);
  packTable[i]=r;
 }
 uint32_t crc=~0u,stable=~0u,total=0;
 for(unsigned i=0;i<sizeof(cardParts)/sizeof(*cardParts);i++){
  uint8_t *buf=cardParts[i].dst;
  uint32_t n=cardParts[i].bytes;
  if(n>PACK_SIZE-total || fread(buf,1,n,f)!=n)goto end;
  if(i==0){
   if(PACK_AUDIO_END>n || PACK_AUDIO_BEGIN>PACK_AUDIO_END)goto end;
   stable=pack_crc(stable,buf,PACK_AUDIO_BEGIN);
   crc=pack_crc(stable,buf+PACK_AUDIO_BEGIN,n-PACK_AUDIO_BEGIN);
   stable=pack_crc(stable,buf+PACK_AUDIO_END,n-PACK_AUDIO_END);
  }else{
   crc=pack_crc(crc,buf,n);
   stable=pack_crc(stable,buf,n);
  }
  total+=n;
 }
 if(total!=PACK_SIZE || fgetc(f)!=EOF || ferror(f) || ~crc!=pack_u32(h+12)){
  result=PACK_DAMAGED;goto end;
 }
 result=(~stable==PACK_LAYOUT)?PACK_OK:PACK_SOURCE;
end:
 if(fclose(f)!=0)result=PACK_READ;
 return result;
}
