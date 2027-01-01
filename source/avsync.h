#pragma once
#include <stdint.h>
#include <stdbool.h>
void avsync_init(void);
void avsync_begin(unsigned channel);
void avsync_audio(uint32_t *left,uint32_t *right);
void avsync_adjust(int direction,bool locked);
void avsync_end(void);
unsigned avsync_ms(void);
bool avsync_available(void);
bool avsync_primed(void);
