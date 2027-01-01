#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { RB_BACK=1, RB_PAUSE, RB_REW, RB_FWD, RB_TOP, RB_NEXT, RB_LOUD, RB_SOFT, RB_MUTE, RB_SEEK=1000 };
typedef struct {
 unsigned num,n,position,gain,ch,delay,held,restarts,skipped,ioMax,log;
 bool old,pause,mute,loading;
} Replay;
typedef struct {unsigned id,seconds,ch;bool old,valid;} Movie;
unsigned movies(unsigned **result);
Movie movie_info(unsigned num);
int replay(unsigned num);
unsigned replay_input(void);
void replay_screen(const Replay *state);
void replay_picture(const uint32_t *picture);
void replay_rest(void);
unsigned pcm_long(const uint32_t *left,const uint32_t *right,unsigned words,unsigned volume);

unsigned replay_log_id(void);
