#pragma once

#include <stdint.h>

#define SPECTRUM_BARS 16
#define SPECTRUM_FRAMES 512

// Turns the latest SPECTRUM_FRAMES mono samples into bar heights (0..1) that jump up and
// sink slowly. Call it for every picture; dt is the time since the last one in seconds.
// pcm NULL = no sound, the bars sink to the ground.
void spectrum_update(const int16_t *pcm, uint32_t rate, float dt, float bars[SPECTRUM_BARS]);
