#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef enum {
    AUDIO_IDLE = 0,   // no stream, outputting silence
    AUDIO_BUFFERING,  // stream connected, filling the prebuffer
    AUDIO_PLAYING,
} audio_state_t;

typedef struct {
    audio_state_t state;
    uint32_t buffered_ms;
    uint32_t buffer_ms;
    uint32_t underruns;
    uint64_t bytes_played;
    int volume;           // 0..100
} audio_stats_t;

esp_err_t audio_init(void);

// Stream lifecycle, called by the single stream writer task.
void audio_stream_begin(void);       // drop old audio, start prebuffering
void audio_stream_end(void);         // play out what is left, then go idle
size_t audio_write(const uint8_t *data, size_t len, TickType_t timeout);

void audio_set_volume(int volume);   // 0..100, saved to NVS
int audio_get_volume(void);
void audio_play_tone(int freq_hz, int ms);
void audio_get_stats(audio_stats_t *out);
const char *audio_state_name(audio_state_t s);
