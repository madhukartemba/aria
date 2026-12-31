#include "linein.h"

#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include "audio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "line_quiet.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "senses.h"

#if CONFIG_ARIA_LINE_IN

static const char *TAG = "linein";

#define START_LEVEL    0.0032f      // -50 dBFS: an empty input is below -70
#define START_BLOCKS   4            // this many in a row (20 ms), so that a click does not count
#define RELEASE_US     20000000LL   // silent for this long: let go of the speaker
#define UNPLUGGED_US   1000000LL    // ...or this long, if there is no plug in the socket
#define SETTLE_US      1500000LL    // after its clock has started, the ADC first has to calm down
#define GAP_US         500000LL     // sound with shorter gaps than this is one stretch...
#define INSIST_US      3000000LL    // ...which has to last this long to interrupt another source
#define ALONE_US       1000000LL    // mixing in a group: nothing else plays for this long
#define UNBLOCK_US     2000000LL    // silent for this long after an interruption: a new start
#define TARGET_MS      20           // ADC and DAC share a clock, so this level stays as it is
#define EXTRA_MS       30           // more than this on top: the output has skipped something

static volatile bool s_on;
static volatile bool s_mix;         // add it to whatever plays instead of being a source
static volatile uint32_t s_sess;
static volatile float s_level;      // mean square

// The clock another source has left stays: a change would make the ADC start over, with a thump.
static uint32_t best_rate(void)
{
    uint32_t rate = audio_get_rate();
    return rate >= 44100 && rate <= AUDIO_CAPTURE_MAX_RATE ? rate : 48000;
}

// Mean square above 20 Hz: the ADC's zero wanders a little.
static float power(const int32_t *pcm, size_t frames, uint32_t rate)
{
    static float low[2];
    const float k = 2 * (float)M_PI * 20 / rate;
    float sum = 0;
    for (size_t i = 0; i < 2 * frames; i++) {
        float x = pcm[i] / 2147483648.0f;
        low[i & 1] += (x - low[i & 1]) * k;
        x -= low[i & 1];
        sum += x * x;
    }
    return sum / (2 * frames);
}

static bool other_source_playing(void)
{
    audio_stats_t st;
    audio_get_stats(&st);
    return st.state == AUDIO_PLAYING && !st.paused && !audio_stream_active(s_sess);
}

static uint32_t begin(bool yields)
{
    const audio_stream_cfg_t cfg = {
        .source = "linein", .prebuffer_ms = TARGET_MS, .max_fill_ms = 500,
        .sample_rate = best_rate(), .format = AUDIO_FMT_S32, .bits = 24, .direct = true, .yields = yields,
    };
    return audio_stream_begin(&cfg);
}

// Only for a group; otherwise the audio task takes the ADC's buffers itself.
static void feed(const int32_t *pcm, size_t frames)
{
    if (audio_direct(s_sess)) return;
    audio_stats_t st;
    audio_get_stats(&st);
    if (st.buffered_ms <= st.target_ms + EXTRA_MS) audio_write(s_sess, pcm, frames * 8, 0);
}

static void linein_task(void *arg)
{
    EXT_RAM_BSS_ATTR static int32_t pcm[2 * AUDIO_CAPTURE_FRAMES];
    uint32_t cut_off = 0, rate = 0;
    bool blocked = false;          // another source has taken over
    int loud = 0;                  // blocks in a row
    int64_t since = 0, last = 0;   // of the sound
    int64_t settled = 0;
    bool open = false;             // mixing: there has been sound lately
    int64_t others = 0;            // mixing: when something else played last
    line_quiet_t quiet = {0};

    for (;;) {
        if (!s_on) {
            if (s_sess) audio_stream_stop(s_sess);
            audio_mix(false, false);
            s_sess = cut_off = 0;
            s_level = 0;
            blocked = false;
            rate = 0;
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        if (!audio_stream_active(s_sess)) audio_capture_listen();
        size_t frames = audio_capture_read(pcm, pdMS_TO_TICKS(200));
        int64_t now = esp_timer_get_time();
        if (!frames || rate != audio_get_rate()) {   // the clock stood still or has changed
            rate = audio_get_rate();
            settled = now + SETTLE_US;
            loud = 0;
            open = false;
        }
        if (!frames) {
            s_level = 0;
            audio_mix(s_mix, false);
            continue;
        }
        const bool empty = senses_line_in_empty();   // what it picks up then is no sound
        const int64_t release = empty ? UNPLUGGED_US : RELEASE_US;
        float p = power(pcm, frames, rate);
        if (empty) p = 0;
        s_level += (p - s_level) / 8;
        loud = p > START_LEVEL * START_LEVEL ? loud + 1 : 0;
        bool sound = loud >= START_BLOCKS && now > settled;
        if (!s_sess && !open) quiet = (line_quiet_t){0};
        else if (line_quiet_sound(&quiet, p, frames, rate)) sound = true;   // quiet passages belong to the music
        if (sound) {
            if (now - last > GAP_US) since = now;
            last = now;
        }
        if (s_mix) {
            open = now > settled && last && now - last < release;
            blocked = false;
            // Mixing is no source, but a group needs one to be sent anything. So with a group line-in
            // becomes one while nothing else plays; whatever it cut off may go on at any time.
            const bool group = !audio_direct_possible();
            if (s_sess && !audio_stream_active(s_sess)) s_sess = 0;   // something else plays, mix from now on
            if (s_sess && (!group || !open)) {
                audio_stream_stop(s_sess);
                s_sess = 0;
            }
            audio_stats_t st;
            audio_get_stats(&st);
            const bool other = !s_sess && (st.state == AUDIO_PLAYING || st.buffered_ms || st.paused);   // paused: it keeps its place
            if (other || s_sess) others = now;
            if (group && open && !s_sess && now - others > ALONE_US) {
                s_sess = begin(true);
                ESP_LOGI(TAG, "for the group");
            }
            if (s_sess) feed(pcm, frames);
            audio_mix(true, open && !s_sess);
            continue;
        }
        open = false;
        audio_mix(false, false);
        if (s_sess && !audio_stream_active(s_sess)) {
            cut_off = s_sess;
            s_sess = 0;
            blocked = true;
            ESP_LOGI(TAG, "another source took over");
        }
        if (blocked && (now - last > UNBLOCK_US || audio_stream_may_resume(cut_off))) blocked = false;
        bool shorten = s_sess && !audio_direct(s_sess) && audio_direct_possible();   // the group has ended
        if (shorten || (!s_sess && sound && !blocked && (now - since > INSIST_US || !other_source_playing()))) {
            s_sess = begin(false);
            ESP_LOGI(TAG, "playing");
        }
        if (!s_sess) continue;
        feed(pcm, frames);
        if (now - last > release) {
            audio_stream_end(s_sess);
            s_sess = 0;
            ESP_LOGI(TAG, "silent, released the speaker");
        }
    }
}

static TaskHandle_t s_task;

bool linein_enabled(void)
{
    return s_on;
}

esp_err_t linein_set_enabled(bool on)
{
    if (!s_task) return ESP_ERR_INVALID_STATE;
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "line_in", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (on) audio_capture_enable(true);
    s_on = on;
    if (!on) audio_capture_enable(false);
    xTaskNotifyGive(s_task);
    return err;
}

bool linein_mix(void)
{
    return s_mix;
}

esp_err_t linein_set_mix(bool on)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "line_mix", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    s_mix = on;
    return err;
}

static bool mixing(void)
{
    audio_stats_t st;
    audio_get_stats(&st);
    return st.mixing;
}

const char *linein_state(void)
{
    return !s_on ? "off" : audio_stream_active(s_sess) || mixing() ? "playing" : "waiting";
}

float linein_delay_ms(void)
{
    if (!audio_stream_active(s_sess) && !mixing()) return 0;
    if (mixing() || audio_direct(s_sess)) return audio_direct_delay_us() / 1000.0f;
    audio_stats_t st;
    audio_get_stats(&st);
    return st.buffered_ms + 6 * AUDIO_CAPTURE_FRAMES * 1000.0f / audio_get_rate();   // the ADC's buffer and the output's
}

float linein_level(void)
{
    float p = s_level;
    return s_on && p > 1e-12f ? 10 * log10f(p) + 3.01f : -120;   // a full-scale sine is 0
}

esp_err_t linein_start(void)
{
    uint8_t on = 0, mix = 0;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "line_in", &on);
        nvs_get_u8(h, "line_mix", &mix);
        nvs_close(h);
    }
    if (on) audio_capture_enable(true);
    s_on = on;
    s_mix = mix;
    // On the core of the playback task and just below it: 20 ms are all it has in hand.
    if (xTaskCreatePinnedToCore(linein_task, "linein", 3072, NULL, 14, &s_task, 1) != pdPASS) return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "%s", on ? "on" : "off");
    return ESP_OK;
}

#endif
