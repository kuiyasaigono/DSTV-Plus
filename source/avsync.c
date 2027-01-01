/* Input audio leads the corresponding tuner picture on our test card.
 * Both outputs use the same rolling history. Only the speakers have
 * a hardware FIFO ahead of them. Count complete samples, not frames. */
#include "player.h"
#include <stdlib.h>
#include <string.h>
enum { DEFAULT_DELAY=26, FIFO=PCM_PREFILL-1, MAX_DELAY=40, DEPTH=MAX_DELAY+1,
       SIDE=4*PCM_WORDS };
typedef struct { uint32_t l[PCM_WORDS],r[PCM_WORDS]; } Block;
static Block *history;
static unsigned filled,pos,channel,changes,requested,applied,cold,used;
static unsigned char tuning[63];
static unsigned ms(unsigned n) {
    return (unsigned)(((uint64_t)n*AUDIO_PERIOD*1000+LIVE_TPS/2)/LIVE_TPS);
}
bool avsync_available(void) {return history!=NULL;}
unsigned avsync_ms(void) {return ms(requested);}
void avsync_init(void) {
    if(!history)history=malloc(sizeof(Block)*DEPTH);
    memset(tuning,DEFAULT_DELAY,sizeof(tuning));
    requested=history?DEFAULT_DELAY:0;
}
void avsync_begin(unsigned ch) {
    channel=ch;
    pos=filled=changes=cold=used=0;
    applied=requested=history?tuning[ch]:0;
    log_event("SYNC_BEGIN ch=%u ready=%u target_ms=%u fifo_ms=%u live_add_ms=%u rec_blocks=%u",
              channel,history!=NULL,ms(requested),ms(FIFO),ms(history?requested-FIFO:0),requested);
}
void avsync_adjust(int dir,bool locked) {
    unsigned before=requested;
    if(history && !locked) {
        if(dir<0 && requested>FIFO)--requested;
        if(dir>0 && requested<MAX_DELAY)++requested;
        if(!dir)requested=DEFAULT_DELAY;
        tuning[channel]=(unsigned char)requested;
        changes+=before!=requested;
    }
    log_event("SYNC_SET ch=%u from_ms=%u to_ms=%u blocks=%u locked=%u",
        channel,ms(before),ms(requested),requested,locked);
}
static Block *past(unsigned ago) {
    if(ago>=filled)return NULL;
    return &history[(pos+DEPTH-ago)%DEPTH];
}
static void fade(uint32_t *dst,const uint32_t *old) {
    /* Short cross-fade only on manual changes or on first audio. */
    for(unsigned i=0;i<64;i++) {
        uint32_t a=old?old[i]:0,b=dst[i];
        int k=2*(int)i+1;
        int x=((int16_t)a*(128-k)+(int16_t)b*k)/128;
        int y=((int16_t)(a>>16)*(127-k)+(int16_t)(b>>16)*(k+1))/128;
        dst[i]=(uint16_t)x|((uint32_t)(uint16_t)y<<16);
    }
}
void avsync_audio(uint32_t *l,uint32_t *r) {
    if(!history){rec_audio(l,r);return;}
    Block *b=history+pos;
    memcpy(b->l,l,SIDE);memcpy(b->r,r,SIDE);
    if(filled<DEPTH)++filled;
    /* Restarting the writer never resets this per-channel history.
     * An early START waits for valid matching PCM before the first picture. */
    Block *capture=past(requested);
    if(capture) {++used;rec_audio(capture->l,capture->r);}
    unsigned delay=requested-FIFO;
    Block *play=past(delay);
    if(play) {
        memcpy(l,play->l,SIDE);memcpy(r,play->r,SIDE);
        if(applied!=requested || filled==delay+1) {
            Block *old=applied!=requested?past(applied-FIFO):NULL;
            fade(l,old?old->l:NULL);fade(r,old?old->r:NULL);
        }
    } else {
        memset(l,0,SIDE);memset(r,0,SIDE);++cold;
    }
    applied=requested;
    pos=(pos+1)%DEPTH;
}
bool avsync_primed(void){return !history || filled>=requested;}
void avsync_end(void) {
    log_event("SYNC_END ch=%u target_ms=%u live_blocks=%u rec_blocks=%u changes=%u startup_silence=%u rec_ready_blocks=%u",
              channel,ms(requested),history?requested-FIFO:0,requested,changes,cold,used);
}
