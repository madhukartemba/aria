#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"

// The microphone of the S31 board. It only ever yields levels: how loud the room is, and whether a test tone can be heard. No
// sound is kept or leaves the speaker. Off unless one of the two needs it, and its light is on for as long as it is on.
#if CONFIG_ARIA_MIC

esp_err_t mic_start(void);                 // after audio_init()
bool mic_running(void);                    // for its light

bool mic_follows_noise(void);              // the volume rises by up to 8 dB when the room gets loud (noise.h)
esp_err_t mic_set_follows_noise(bool on);  // saved; off by default

// Plays a tone for a second and listens for it: is the amplifier on, does the cable carry sound? The answer is in mic_json().
esp_err_t mic_check(void);                 // ESP_ERR_INVALID_STATE while something plays

int mic_json(char *out, size_t size);      // a member for /status with a comma behind it

// For audio.c: what goes to the DAC, s32 stereo; NULL while the DAC is silent. Never waits.
void mic_played(const int32_t *pcm, uint32_t frames, uint32_t rate);

#endif
