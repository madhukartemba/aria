#pragma once
// Plays what the simulated DAC gets on this Mac's own speakers, at the right time.
#include <stdint.h>

// Returns how much earlier than it is heard the sound must be handed over, in us; < 0: failed.
double mac_out_start(double (*now_us)(void));
// `frames` (at most 240) stereo frames, the first of which is to be heard at `at_us`.
void mac_out_play(const int32_t *pcm, int frames, double at_us, double rate);
// Buffers played so far, and how many of them had to go without some of the sound.
void mac_out_stats(uint32_t *buffers, uint32_t *short_of);
