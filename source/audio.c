#include <nds.h>
#include "player.h"
_Static_assert(TICK_FREQ==LIVE_TPS && PCM_TIMER%32==0, "check PCM clock");
_Static_assert(PCM_TIMER==352 && PCM_WORDS*4==3200, "stereo source layout");

uint64_t stream_ticks(void) { return tickGetCount(); }
static unsigned editHeld;
bool reserve_owns_b(void){return reserve_active() || (editHeld&KEY_B)!=0;}
unsigned stream_buttons(void) {
    scanKeys();
    unsigned k=keysHeld();
    /* Route modal input before the TV controls. A held B or direction
     * must not escape into the channel, volume, or stop actions. */
    if(reserve_active()){
        if(pmShouldReset() || (k&KEY_LID))return KEYSTOP;
        unsigned down=keysDown();touchPosition p={0};
        if(down&KEY_TOUCH)touchRead(&p);
        reserve_controls(down,k,p.px,p.py);
        editHeld=k;
        return 0;
    }
    editHeld&=k;
    k&=~editHeld;
    static unsigned gameHeld;
    bool gaming=game_keys(keysDown() & ~KEY_TOUCH);
    if(!gaming && (keysDown()&KEY_B))gaming=yan_back();
    if(gaming)gameHeld=k&(KEY_SELECT|KEY_X|KEY_Y|KEY_L|KEY_R|KEY_A|KEY_B|KEY_START|KEY_LEFT|KEY_RIGHT|KEY_UP|KEY_DOWN);
    gameHeld&=k;
    k&=~gameHeld;
    static bool held;
    unsigned touch=0;
    if((k&KEY_TOUCH) && !held){
        touchPosition pos;
        touchRead(&pos);
        touch=remote_touch(pos.px,pos.py);
    }
    else if(k&KEY_TOUCH){
        touchPosition pos;touchRead(&pos);memo_drag(pos.px,pos.py);
    }else memo_release();
    held=(k&KEY_TOUCH)!=0;
    if(reserve_active()){editHeld=k;return 0;}
    if(touch)return touch;
    if(gaming || game_keys(0))return (pmShouldReset() || (k&KEY_LID))?KEYSTOP:0;
    if(keysDown()&(KEY_X|KEY_Y|KEY_SELECT|KEY_START|KEY_A|KEY_LEFT|KEY_RIGHT|KEY_UP|KEY_DOWN))
        if(!(keysDown()&(KEY_LEFT|KEY_RIGHT)))ui_se((k&KEY_SELECT)?UI_CUE(11):(k&KEY_START)?UI_CUE(54):SE_BUTTON);
    return ((pmShouldReset() || (k&(KEY_B|KEY_LID)))?KEYSTOP:0) |
        ((k&(KEY_L|KEY_R))?KEYMARK:0) | ((k&KEY_LEFT)?KEYDOWNCH:0) | ((k&KEY_RIGHT)?KEYUPCH:0) |
        ((k&KEY_SELECT)?KEYCAPTION:0) | ((k&KEY_A)?KEYRETRY:0) | ((k&KEY_Y)?KEYMODE:0) | ((k&KEY_X)?KEYMUTE:0) |
        ((k&KEY_START)?(KEYREC|KEYREC_PAD):0) | ((k&KEY_UP)?KEYLOUD:0) | ((k&KEY_DOWN)?KEYSOFT:0);
}

void pcm_boot(void) {
    static bool initialized;
    if(!initialized) {
        soundInit();
        soundPowerOn();
        soundSetAutoUpdate(false);
        soundSetMixerVolume(127);
        soundSynchronize();
        initialized=true;
    }
}
void pcm_commit(void *p,unsigned bytes) {
    DC_FlushRange(p,bytes);
}
unsigned pcm_check(void) {
    return soundGetActiveChannels()&PCM_MASK;
}
void pcm_stop(void) {
    soundStop(PCM_MASK);
    soundSynchronize();
}
void pcm_gain(unsigned volume) {
    soundChSetVolume(4,volume);
    soundChSetVolume(5,volume);
}
unsigned pcm_start(const uint32_t *left,const uint32_t *right,unsigned volume) {
    soundPreparePcm(4,volume,0,PCM_TIMER,SoundMode_Repeat,SoundFmt_Pcm16,
                    left,0,PCM_SLOTS*PCM_WORDS);
    soundPreparePcm(5,volume,127,PCM_TIMER,SoundMode_Repeat,SoundFmt_Pcm16,
                    right,0,PCM_SLOTS*PCM_WORDS);
    soundStart(PCM_MASK);
    return pcm_check();
}
