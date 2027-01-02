#pragma once
#include <stdint.h>
#include <stdbool.h>

/* All API calls run on the live player thread. Only the disk worker
 * opens files. In particular it never calls the log or the card driver. */
enum RecStatus { REC_IDLE, REC_STARTING, REC_ACTIVE, REC_SAVING, REC_SAVED,
                 REC_SLOW, REC_FULL, REC_SD, REC_RAM, REC_SHORT };
typedef struct {
    unsigned state, number, seconds;
} RecView;
void rec_init(void);
void rec_release(void);
void rec_channel(unsigned channel);
void rec_toggle(bool startButton);
bool rec_timer_start(unsigned timerId);
bool rec_timer_stop(void);
bool rec_busy(void);
bool rec_capturing(void);
bool rec_filter_window(void);
void rec_discontinuity(void);
void rec_audio(const uint32_t *l,const uint32_t *r);
void rec_video(const uint32_t *frame);
void rec_poll(void);
bool rec_pause(void);
void rec_finish(const char *reason);
RecView rec_view(void);
unsigned rec_revision(void);
RecView rec_result(void);
