#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Optical output: S/PDIF for an LED at a TOSLINK cable. Whatever the DAC plays, after equalizer and
// volume, on I2S1 with the same clock divider, so the two never drift apart. Between songs it goes on
// with silence, because receivers need a moment to lock on.
bool optical_enabled(void);
esp_err_t optical_set_enabled(bool on);   // at once, and remembered
uint32_t optical_gaps(void);              // since the start, for diagnosis

// For audio.c
void optical_init(uint32_t rate);         // starts it if it is turned on
void optical_release_clock(void);         // before the DAC's clock is changed...
void optical_set_rate(uint32_t rate);     // ...and after
void optical_trim(uint32_t clkm_div);     // I2S0's fraction of the clock divider
void optical_write(const int32_t *pcm);   // OPTICAL_FRAMES s32 stereo frames, NULL = silence; never waits
void optical_silence(void);               // no more writes for now
#define OPTICAL_FRAMES 240
