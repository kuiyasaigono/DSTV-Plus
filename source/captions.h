#pragma once
#include <stdint.h>
#include <stdbool.h>

/* Snapshot common to the renderer, recording queue and AVI padding.
 * Rows are in reading order. count <= 90. No pointers on disk. */
typedef struct {
 uint16_t event;
 uint8_t genre,minor,count,rows[3];
 uint16_t text[90];
} TVText;
_Static_assert(sizeof(TVText)==188,"caption packet layout");
void cc_snapshot(TVText *out);
unsigned cc_replay_strip(const TVText *text);
/* Public player interface. The placement persists across retunes. */
enum { CC_TOP, CC_LOWER, CC_OFF };
void cc_reset(void);
void cc_begin(unsigned channel);
void cc_change(void);
void cc_menu(void);
unsigned cc_position(void);
unsigned cc_revision(void);
unsigned cc_pages(void);
unsigned cc_errors(void);
uint64_t cc_last_clock(void);
void cc_video(const uint32_t *header);
void cc_present(void);
unsigned cc_rows(void);
const uint16_t *cc_glyphs(unsigned *len);
const uint32_t *cc_pixels(void);
void cc_lower_blit(uint16_t *dest);
void cc_service(bool permit_request);
bool cc_idle(void);
void cc_finish(bool changing);

/* Only the receiver's normal caption query and response FIFO. */
bool cc_count(uint32_t *n);
bool cc_request(void);
bool cc_read(uint32_t *v,bool packed);
