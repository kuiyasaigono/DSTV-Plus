#pragma once
#include "diag.h"
#include "guide.h"
#include "captions.h"
#include "record.h"
#include "avsync.h"

/* Ticks run at system_clock/64. The sound timer runs at system_clock/2.
 * The cartridge stream uses 1600 signed, planar PCM samples per side. */
enum { PCM_TIMER=352, PCM_SAMPLES=1600, PCM_WORDS=PCM_SAMPLES/2,
       PCM_SLOTS=12, PCM_PREFILL=5, AUDIO_PERIOD=PCM_SAMPLES*(PCM_TIMER/32),
       LIVE_TPS=0x1ff61fe/64, PCM_MASK=(1u<<4)|(1u<<5) };
enum { KEYSTOP=1, KEYDOWNCH=2, KEYUPCH=4, KEYRETRY=8,
       KEYMUTE=16, KEYLOUD=32, KEYSOFT=64, KEYMODE=128, KEYMARK=256, KEYCAPTION=512, KEYREC=1024, KEYDIAL=2048, KEYDELAY=4096, KEYAHEAD=8192, KEYDEFAULT=16384, KEYREC_PAD=32768 };
enum PlayerExit { PLAY_STOP, PLAY_CHANGE, PLAY_ERROR, PLAY_TIMING, PLAY_RESCUE, PLAY_NO_LOCK };

typedef struct {
    unsigned ch, seconds, fps10, gain, file, signal, recoveries;
    bool muted, video, sound, speaker, sequential, marked;
    unsigned syncPanel;
} LiveView;

void player_reset(void);
unsigned remote_target(void);
unsigned remote_activity(void);
unsigned remote_speed(void);
unsigned yan_reactions(bool genre);
unsigned yan_native(void);
unsigned yan_context(void);
unsigned yan_matched(void);
bool yan_back(void);
unsigned remote_change(void);
unsigned remote_touch(unsigned x,unsigned y);
void memo_drag(unsigned x,unsigned y);
void memo_release(void);
void speaker_profile(bool outdoor);
void remote_begin(unsigned ch);
void ui_se(unsigned effect);
void remote_cursor(unsigned from,unsigned to);
bool remote_progress(void);
enum { SE_BUTTON=1, SE_BACK=2, SE_OK=5, SE_TITLE=130, SE_YAN_END=132, SE_OFF=0 };
#define UI_CUE(id) (5u+(id))
#define GW_CUE(id) (96u+(id))
enum PlayerExit play_channel(Report *r,unsigned *next,bool switched);
bool stream_service(void);
bool stream_video(uint32_t **picture, uint32_t *flags, bool sequential);
enum Phase stream_reselect(unsigned channel);
bool stream_align(bool switched,uint64_t *stamp);
bool stream_flags(uint32_t *f);
bool stream_pending(uint32_t *after,uint32_t *ref);
bool stream_audio(uint32_t *left, uint32_t *right, uint32_t *flags);
bool stream_reception(unsigned *status);
bool stream_interrupted(void);
void stream_show(const LiveView *view);
void screen_stats(unsigned *flips,unsigned *vblanks,unsigned *fallback);
void stream_picture(const uint32_t *p);
uint64_t stream_ticks(void);
unsigned stream_buttons(void);
void pcm_boot(void);
unsigned pcm_start(const uint32_t *left,const uint32_t *right,unsigned volume);
unsigned pcm_check(void);
void pcm_gain(unsigned volume);
void pcm_commit(void *p,unsigned bytes);
void pcm_stop(void);

bool game_keys(unsigned k);
bool game_owns_b(void);

bool reserve_active(void);
void reserve_controls(unsigned down,unsigned held,unsigned x,unsigned y);
bool reserve_owns_b(void);
