#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { TIMER_COUNT=4, TIMER_LEAD=20 };
typedef struct { int64_t start,end; uint32_t ch,clock; } Booking;
/* 0 denotes a console-clock entry. The tagged bias keeps the exact
 * broadcast time entered by the user even if the station later changes. */
enum { TV_BIAS=0x54000000+86400 };
static inline int timer_offset(uint32_t tag){return tag?(int)tag-TV_BIAS:0;}
static inline uint32_t timer_clock(int64_t rtc,int64_t tv){
    if(rtc<=0 || tv<=0 || tv-rtc < -86400 || tv-rtc > 86400)return 0;
    return TV_BIAS+(int)(tv-rtc);
}
void timer_log_plan(void);
enum TimerResult { T_OK,T_BAD,T_OVERLAP,T_WRITE,T_SAVED,T_CANCEL,T_MISSED,T_FAILURE };
void timer_load(void);
Booking timer_item(unsigned i);
int timer_set(unsigned i,Booking item,int64_t now);
int timer_status(void);
unsigned timer_clip(void);
int timer_next(void);
bool timer_near(void);
void timer_idle(void);
unsigned timer_arm(void);
int timer_service(unsigned ch,bool primed,uint64_t tick);
void timer_result(unsigned ch);
void timer_aborted(void);
void timer_reset_arm(void);
bool timer_waiting(unsigned ch);
bool timer_active(void);

int timer_submit(unsigned i,Booking b,int64_t now);
bool timer_pending(void);
bool timer_locked(void);
void timer_io(void);
void timer_commit(void);
int timer_reply(void);
