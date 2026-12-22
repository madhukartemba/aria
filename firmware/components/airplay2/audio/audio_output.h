// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What the receiver needs from the audio output; implemented by port.c.

#include <stdint.h>

void audio_output_flush(void);
void audio_output_set_source_rate(int rate);
uint32_t audio_output_get_hardware_latency_us(void);
int64_t audio_output_get_next_playout_time_ns(int64_t now_us);
