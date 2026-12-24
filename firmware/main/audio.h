#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

// Sources write stereo interleaved PCM in their session's format and sample rate.
// Internally everything is s32 (left-justified), so 24-bit sources keep all bits.

typedef enum {
    AUDIO_FMT_S16 = 0,   // s16le (AirPlay, TCP)
    AUDIO_FMT_S24_3LE,   // packed 24-bit little-endian, 3 bytes per sample (USB)
    AUDIO_FMT_S32,       // s32 native, left-justified (DLNA)
} audio_format_t;

typedef enum {
    AUDIO_IDLE = 0,   // no stream, outputting silence
    AUDIO_BUFFERING,  // stream active, filling the prebuffer
    AUDIO_PLAYING,
} audio_state_t;

typedef struct {
    const char *source;      // shown in /status, e.g. "tcp", "airplay"
    uint32_t prebuffer_ms;   // audio collected before playback starts
    uint32_t max_fill_ms;    // audio_write waits while the buffer holds this much
    bool drift_correct;      // hold the level at prebuffer_ms by dropping/repeating
                             // single frames (for push sources with their own clock)
    uint32_t sample_rate;    // 0 = CONFIG_ARIA_SAMPLE_RATE; the DAC clock follows the stream
    audio_format_t format;   // what audio_write() gets
    uint8_t bits;            // source resolution shown in /status; 0 = from format
    // Instead of audio_write(), for a source that plays at given times (sync.c): the audio
    // task calls this for every buffer. It fills `frames` s32 stereo frames, the first of
    // which is heard at heard_us (esp_timer clock), and returns true; false = nothing yet.
    bool (*render)(int32_t *out, size_t frames, int64_t heard_us);
} audio_stream_cfg_t;

typedef struct {
    audio_state_t state;
    const char *source;
    uint32_t buffered_ms;
    uint32_t target_ms;
    uint32_t underruns;
    uint32_t drift_drops;
    uint32_t drift_repeats;
    uint64_t bytes_played;
    int volume;              // 0..100
    bool paused;
    bool muted;
    uint32_t sample_rate;
    uint8_t bits;            // resolution of the playing source (0 when idle)
    const char *last_source; // like source, but kept after it ends; "" before the first
    uint32_t quiet_ms;       // how long the output has been silent
} audio_stats_t;

esp_err_t audio_init(void);

// Start a stream; the previous one (any source) is cut off. Returns a session id.
uint32_t audio_stream_begin(const audio_stream_cfg_t *cfg);
bool audio_stream_active(uint32_t id);
// For a session cut off by another source whose audio keeps coming: true once it may
// begin again. The speaker must have been free for a moment (1 s, more than a gap between
// tracks); the source cut off last goes first, others wait 3 s.
bool audio_stream_may_resume(uint32_t id);
void audio_stream_end(uint32_t id);     // play out what is buffered, then idle
void audio_stream_stop(uint32_t id);    // drop buffered audio, idle now
void audio_stream_flush(uint32_t id);   // drop buffered audio, prebuffer again
void audio_stream_pause(uint32_t id, bool pause);   // keep the buffer, output silence
uint32_t audio_stream_position_ms(uint32_t id);    // audio of this session played so far
uint64_t audio_stream_played_frames(uint32_t id);
uint32_t audio_buffered_frames(void);              // frames in the buffer now
// len need not be a whole number of frames (a partial frame is kept for the next
// call). Returns bytes consumed. Writes for a stale session are discarded (and reported consumed).
size_t audio_write(uint32_t id, const void *data, size_t len, TickType_t timeout);

// Run the DAC clock slightly faster (> 0) or slower than the sample rate, until this session
// ends. The samples stay untouched.
void audio_trim_rate(uint32_t id, double ppm);

void audio_set_volume(int volume, bool persist);   // 0..100; persist: saved 2 s after the last change
int audio_get_volume(void);
void audio_set_mute(bool mute);
bool audio_get_mute(void);
bool audio_clocks_running(void);                   // I2S clocks on (they stop 2 s after the last sound)
uint32_t audio_get_rate(void);
void audio_play_tone(int freq_hz, int ms);
void audio_play_chime(void);                       // the welcome chime
bool audio_chime_enabled(void);                    // play it at startup (NVS, default from Kconfig)
esp_err_t audio_set_chime_enabled(bool on);
void audio_get_stats(audio_stats_t *out);
// Diagnostics: move the I2S pins at runtime (not saved).
esp_err_t audio_i2s_reconfig(int bck, int ws, int dout);
const char *audio_state_name(audio_state_t s);

// For the display: keep a copy of the latest samples played (mono, before the volume).
esp_err_t audio_scope_enable(void);
bool audio_scope_read(int16_t *out, size_t frames);   // the latest ones; false: not enabled
