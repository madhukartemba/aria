#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "sync_core.h"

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
    bool direct;             // line-in: the audio task takes the ADC's buffers itself, without a
                             // stream buffer; see audio_direct()
    bool low;                // may go to a group with a low delay, coded: see low_ms of audio_tap_enable().
                             // Always so with `direct`. At most 48 kHz
    bool yields;             // a source that this one has cut off may go on at any time
    // Instead of audio_write(), for a source that plays at given times (sync.c): the audio
    // task calls this for every buffer. It fills `frames` s32 stereo frames, the first of
    // which is heard at heard_us (esp_timer clock), and returns true; false = nothing yet.
    bool (*render)(int32_t *out, size_t frames, int64_t heard_us);
    bool near;               // with render: into the output buffer that is played next instead of the
                             // last one of the queue, 5 ms ahead instead of 27. Not in a group.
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
    bool mixing;             // line-in is added to it (audio_mix())
    bool resumed;            // the source had been cut off and went on by itself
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

// For playing on other speakers too (group.c): read what this speaker is about to play, and
// when. Playback then starts lead_ms later, so that others get it in time, and clock drift is
// corrected with audio_trim_rate() instead of dropping frames. 0 = off.
// low_ms: a shorter lead for line-in and sources with cfg.low, which are not kept waiting for anything else either.
// 0 = as the rest.
void audio_tap_enable(uint32_t lead_ms, uint32_t low_ms);
typedef struct {
    uint32_t line;           // stretch of audio without a break; 0 = nothing to play right now
    uint32_t finished;       // the last line that was played to its end, not broken off
    uint32_t rate;
    uint8_t bits;
    int64_t played, end;     // frames of the line handed to the output, and available so far
    bool last;               // no more will follow after `end`
    bool low;                // with low_ms
    float ppm;               // how much faster than `rate` it plays
    sync_line_t time;        // sync_line_time(): when a frame is heard (esp_timer clock)
} audio_tap_t;
void audio_tap_get(audio_tap_t *out);
// Copies s32 stereo frames; false if they are not all there (any more).
bool audio_tap_read(uint32_t line, int64_t frame, int32_t *out, size_t frames);

// Line-in (linein.c): what the ADC on the DAC's clocks delivers, s32 stereo at the current rate.
// While it is on, the clocks run all the time. Reading gives AUDIO_CAPTURE_FRAMES frames at once
// or 0 (nothing came in time, or the clocks were changed).
#define AUDIO_CAPTURE_FRAMES 240
#define AUDIO_CAPTURE_MAX_RATE 48000     // above it the ADC gets no clock: see mclk_update()
void audio_capture_enable(bool on);
size_t audio_capture_read(int32_t *out, TickType_t timeout);
// Whether this session plays the ADC directly: a few ms late instead of about 50. Not while others
// play along (group.c), who need more time; then the source has to audio_write() as usual.
bool audio_direct(uint32_t id);
bool audio_direct_possible(void);
uint32_t audio_direct_delay_us(void);    // from the ADC's buffer to the DAC, without their filters
// In a group it is added to what is sent to the others as well, and is as late as that.
// Adds the ADC's sound to whatever plays, or to silence, without being a source itself: straight into the
// output buffer that is played next, as late as a direct session. Not above AUDIO_CAPTURE_MAX_RATE.
// possible: the setting; on: there is sound.
void audio_mix(bool possible, bool on);
void audio_capture_listen(void);         // nothing plays: back to a rate at which it can hear

void audio_set_volume(int volume, bool persist);   // 0..100, but not above the limit; persist: saved 2 s after the last change
int audio_get_volume_limit(void);
void audio_set_volume_limit(int limit);            // AUDIO_LIMIT_MIN..100, saved like the volume
#define AUDIO_LIMIT_MIN 10
int audio_get_volume(void);
void audio_set_mute(bool mute);
bool audio_get_mute(void);
void audio_set_fade(float factor);                 // 0..1 on top of the volume, not shown or saved (sleep.c)
int32_t audio_get_fade(void);                      // the same, Q30
// Which side of the music this speaker plays. Left and right only while others play along (a stereo pair):
// alone it plays both. NVS `device`/`channel`.
typedef enum { AUDIO_STEREO, AUDIO_LEFT, AUDIO_RIGHT, AUDIO_MONO, AUDIO_CHANNELS } audio_channel_t;
audio_channel_t audio_get_channel(void);
void audio_set_channel(audio_channel_t c);         // saved 2 s later
void audio_set_company(bool others);               // group.c: others play what this speaker does
bool audio_clocks_running(void);                   // I2S clocks on (they stop 2 s after the last sound)
uint32_t audio_get_rate(void);
void audio_play_tone(int freq_hz, int ms);
void audio_silence_dac(bool silent);   // sound goes on, but only to Bluetooth headphones: neither the DAC nor the optical output has any
void audio_volume_elsewhere(bool on);  // meanwhile the headphones turn it up and down themselves and get it at full volume
bool audio_dac_silenced(void);
void audio_set_lift(float db);         // on top of the volume, 0 or more; never beyond full volume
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
