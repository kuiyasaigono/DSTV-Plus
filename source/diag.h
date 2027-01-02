#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifndef LOGDIR
#define LOGDIR "sd:/DSTVLOG"
#endif
enum { MAX_HITS=5 };
enum Phase {MENU, CHECK, LOAD, START, UPLOAD, TUNE, CAPTURE, DONE, PART,
    NO_LOCK, EMPTY, SESSION, MISMATCH, PROBLEM, CANCEL, SDFAIL, CLOCKFAIL,
    BLACK_SILENT, VIDEO_ONLY, AUDIO_ONLY, PLAYED, NUM_PHASES};
typedef struct {
    enum Phase state;
    unsigned number, error, channel, percent, areaMs;
    unsigned videos, audios, rounds;
    unsigned found, scanned, previewCh, goal;
    unsigned seconds, fps10, picture, resync, speakers;
    bool saved,recovering;
    const char *stage;
} Report;
void render(const Report *r);
void show_saving(void);
void show_step(const char *name, unsigned pct);
void log_event(const char *format, ...) __attribute__((format(printf,1,2)));
bool log_ok(void);
void run_test(Report *r,unsigned channel);
const uint16_t *preview_pixels(void);
uint64_t now_us(void);
bool start_clock(void);
bool delay_us(unsigned time);
bool user_stop(void);
bool slot_open(void);
void slot_close(void);
bool slot_empty(void);
bool io(uint8_t op, uint8_t port, uint32_t addr, uint16_t param, uint32_t *dst);

void run_receiver(Report *report,unsigned channel,bool quick);
