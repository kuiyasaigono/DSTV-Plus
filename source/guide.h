#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef struct {
 uint16_t title[71],detail[186];
 unsigned start,duration,day,id,genre;
 bool valid;
 uint8_t subPlusOne; /* Uses former padding, 0=unknown for legacy snapshots. */
} Programme;
typedef struct {
 Programme programme[2];
 uint16_t name[18];
 unsigned remote,tsid;
 uint64_t received;
} Station;
const Station *station(unsigned ch);
void guide_begin(unsigned channel);
void guide_enable(bool on);
bool guide_enabled(void);
void guide_refresh(void);
bool guide_busy(void);
void guide_service(bool permit);
void guide_end(void);
unsigned guide_revision(void);
int64_t guide_wall(void);
bool guide_clock(unsigned *hour,unsigned *minute,unsigned *day);
bool guide_query(unsigned mask);
unsigned key_to_channel(unsigned key);
void set_preset(unsigned key,unsigned ch);
void remember_channel(unsigned ch);

enum { SCAN_AREA=63 };
void guide_area(const unsigned char *channels);
void guide_sweep(unsigned ch,unsigned pass);
bool guide_filter(bool collect);
bool guide_fault(void);
bool guide_empty_confirmed(unsigned minimum);
unsigned guide_parts(unsigned ch);
void area_progress(unsigned pass,unsigned index,unsigned count,unsigned ch,unsigned seconds,unsigned ready);
void guide_clear_list(void);

unsigned guide_recall(unsigned region);
int guide_store(unsigned region);

bool guide_blank_limit(unsigned minimum);
bool area_first_only(void);
bool area_shortcut(void);
