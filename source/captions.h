#pragma once
#include <stdint.h>
#include <stdbool.h>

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
