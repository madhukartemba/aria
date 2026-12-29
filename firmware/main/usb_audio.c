#include "usb_audio.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include "audio.h"
#include "name.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "group.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#if CONFIG_IDF_TARGET_ESP32S3
#include "soc/rtc_cntl_reg.h"
#endif
#include "tusb.h"
#include "usb_device_uac.h"

static const char *TAG = "usb_audio";

#define STOPPED_US     (300 * 1000LL)    // no packets this long: the host stopped the stream
#define RELEASE_US     (5 * 1000000LL)   // silence this long: let other sources have the speaker
#define UNBLOCK_US     (1 * 1000000LL)   // after being cut off, wait for this much silence
#define INSIST_US      (3 * 1000000LL)   // sound must last this long to interrupt another source...
#define INSIST_GAP_US  (500 * 1000LL)    // ...with no pause longer than this
#define SOUND_LEVEL    (8 << 16)         // samples within +-8 (of 16 bits) count as silence
#define BPS            CONFIG_UAC_BYTES_PER_SAMPLE

// Feedback control: the host sends at the rate we ask for, so steering it from the
// buffer level makes it follow the DAC clock. The level is averaged over ~0.5 s and
// an error is corrected over ~2 s (critically damped); the rate stays within 0.5%.
#define FB_EMA_ALPHA   (1.0f / 512)      // per ~1 ms callback
#define FB_CORRECT_S   2.0f
#define FB_MAX_PPM     5000

// ~50 ms buffered. Feedback keeps the level there; dropping/repeating single frames
// is only the fallback for a host that ignores it.
static const audio_stream_cfg_t USB_CFG = {
    .source = "usb",
    .prebuffer_ms = 50,
    .max_fill_ms = 250,
    .drift_correct = true,
    .low = true,
#if BPS == 3
    .format = AUDIO_FMT_S24_3LE,
#else
    .format = AUDIO_FMT_S16,
#endif
    .bits = CONFIG_UAC_BIT_RESOLUTION,
};

static SemaphoreHandle_t s_lock;
static bool s_started;
static uint32_t s_sess;
static int64_t s_last_rx_us, s_last_sound_us;
static int64_t s_sound_since_us;   // start of the current stretch of sound
static uint32_t s_cut_off;   // our session that another source interrupted
static bool s_blocked;   // another source took over while the host was still playing;
                         // cleared when the host goes quiet or the speaker is idle again
static uint32_t s_rate;  // sample rate of s_sess
static float s_fb_level = -1;   // averaged buffer level, frames; < 0 = not steering yet

static bool has_sound(const uint8_t *p, size_t len)
{
    for (size_t i = 0; i + BPS <= len; i += BPS) {
        int32_t v = (int32_t)((uint32_t)p[i + BPS - 1] << 24 | (uint32_t)p[i + BPS - 2] << 16
#if BPS == 3
                              | (uint32_t)p[i] << 8
#endif
                              );
        if (v > SOUND_LEVEL || v < -SOUND_LEVEL) {
            return true;
        }
    }
    return false;
}

// Computers play short sounds (notifications, clicks) on their own; those must not cut
// off music from another source.
static bool other_source_playing(void)
{
    audio_stats_t st;
    audio_get_stats(&st);
    return st.state == AUDIO_PLAYING && !st.paused && st.source != USB_CFG.source;
}

// Called for every batch: tell the host how fast to send.
static void update_feedback(void)
{
    uint32_t nominal = uac_device_nominal_feedback();
    audio_stats_t st;
    if (!s_sess || !audio_stream_active(s_sess) || (audio_get_stats(&st), st.state != AUDIO_PLAYING)) {
        s_fb_level = -1;
        uac_device_set_feedback(nominal);
        return;
    }
    float level = audio_buffered_frames();
    if (s_fb_level < 0) {
        s_fb_level = level;
    }
    s_fb_level += (level - s_fb_level) * FB_EMA_ALPHA;
    float target = (float)s_rate * st.target_ms / 1000;   // more than USB_CFG's in a group without "Low delay"
    // frames per second to add, as 16.16 frames per ms
    float adjust = (target - s_fb_level) / FB_CORRECT_S / 1000 * 65536;
    float limit = (float)nominal * FB_MAX_PPM / 1e6f;
    if (adjust > limit) adjust = limit;
    if (adjust < -limit) adjust = -limit;
    uac_device_set_feedback((uint32_t)((int32_t)nominal + (int32_t)adjust));
}

// Called by the UAC speaker task with the audio received since the last call (~1 ms).
// Must not block: until it returns, further packets wait in the driver's small FIFO.
static esp_err_t on_output(uint8_t *buf, size_t len, void *ctx)
{
    int64_t now = esp_timer_get_time();
    bool sound = has_sound(buf, len);
    uint32_t rate = uac_device_get_sample_rate();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_last_rx_us = now;
    if (sound) {
        if (now - s_last_sound_us > INSIST_GAP_US) {
            s_sound_since_us = now;
        }
        s_last_sound_us = now;
    }
    if (s_sess && !audio_stream_active(s_sess)) {   // newest source won
        s_cut_off = s_sess;
        s_sess = 0;
        s_blocked = true;
        ESP_LOGI(TAG, "another source took over");
    }
    if (s_blocked && !sound && now - s_last_sound_us > UNBLOCK_US) {
        s_blocked = false;   // the host has gone quiet; the next sound is a new play
    }
    if (s_blocked && sound && audio_stream_may_resume(s_cut_off)) {
        // Whatever took over has finished: fall back to the computer, like a TV
        // returning to its input.
        s_blocked = false;
    }
    if (s_sess && rate != s_rate) {   // the host switched rates: start over at the new one
        audio_stream_stop(s_sess);
        s_sess = 0;
        s_blocked = false;
    }
    if (!s_sess && sound && !s_blocked &&
        (now - s_sound_since_us > INSIST_US || !other_source_playing())) {
        audio_stream_cfg_t cfg = USB_CFG;
        cfg.sample_rate = rate;
        s_sess = audio_stream_begin(&cfg);
        s_rate = rate;
        ESP_LOGI(TAG, "playing, %" PRIu32 " Hz %d-bit", rate, CONFIG_UAC_BIT_RESOLUTION);
    }
    if (s_sess) {
        audio_write(s_sess, buf, len, 0);
        if (now - s_last_sound_us > RELEASE_US) {   // stream left open but silent
            audio_stream_end(s_sess);
            s_sess = 0;
            ESP_LOGI(TAG, "silent, released the speaker");
        }
    }
    update_feedback();
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

static void watchdog(void *arg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (esp_timer_get_time() - s_last_rx_us > STOPPED_US) {
        if (s_sess) {
            audio_stream_end(s_sess);
            s_sess = 0;
            ESP_LOGI(TAG, "host stopped");
        }
        s_blocked = false;
    }
    xSemaphoreGive(s_lock);
}

// Host volume and mute only apply while USB is what's playing: hosts also send their
// saved level when they enumerate the device, which must not change Aria's volume.
static void on_volume(uint32_t volume, void *ctx)
{
    if (s_sess && audio_stream_active(s_sess)) {
        group_set_volume(volume > 100 ? 100 : (int)volume);
    }
}

static void on_mute(uint32_t mute, void *ctx)
{
    if (s_sess && audio_stream_active(s_sess)) {
        group_set_mute(mute != 0);
    }
}

bool usb_audio_enabled(void)
{
    uint8_t on = 1;
    nvs_handle_t h;
    if (nvs_open("device", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "usb_audio", &on);
        nvs_close(h);
    }
    return on != 0;
}

esp_err_t usb_audio_set_enabled(bool on)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("device", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "usb_audio", on);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    return err;
}

const char *usb_audio_state(void)
{
    if (!s_started) return "off";
    if (s_sess && audio_stream_active(s_sess)) return "playing";
    return tud_mounted() ? "connected" : "unplugged";
}

bool usb_audio_has_keys(void)
{
    return s_started && tud_mounted() && !tud_suspended();
}

bool usb_audio_key(usb_key_t key)
{
    static const uint16_t USAGE[] = {
        [USB_KEY_PLAYPAUSE] = HID_USAGE_CONSUMER_PLAY_PAUSE,
        [USB_KEY_NEXT] = HID_USAGE_CONSUMER_SCAN_NEXT_TRACK,
        [USB_KEY_PREV] = HID_USAGE_CONSUMER_SCAN_PREVIOUS_TRACK,
    };
    return usb_audio_has_keys() && uac_device_press_key(USAGE[key]);
}

uint32_t usb_audio_lost(void)
{
    return s_started ? uac_device_lost_frames() : 0;
}

const char *usb_audio_host(void)
{
    if (!s_started || !tud_mounted()) return "";
    switch (uac_host_guess()) {
    case UAC_HOST_MACOS: return "macos";
    case UAC_HOST_OTHER: return "other";
    default: return "unknown";
    }
}

// The component's USB strings are build-time constants. Computers show the speaker
// interface's name as the output's name (it defaults to "speaker"), so all names are
// the speaker's name; a rename shows after the next plug-in or restart. The serial
// number is the MAC, so a computer with two Arias keeps their settings apart.
extern char const *string_desc_arr[];   // components/usb_device_uac/tusb/usb_descriptors.c
static void set_usb_strings(void)
{
    static char serial[13], name[32];   // TinyUSB sends at most 31 characters
    name_get(name, sizeof name);
    string_desc_arr[2] = name;   // product
    string_desc_arr[4] = name;   // audio control interface
    string_desc_arr[5] = name;   // speaker interface
    uint8_t mac[6];
    if (esp_read_mac(mac, ESP_MAC_BASE) == ESP_OK) {
        snprintf(serial, sizeof serial, "%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        string_desc_arr[3] = serial;
    }
}

esp_err_t usb_audio_start(void)
{
    if (!usb_audio_enabled()) {
#if CONFIG_IDF_TARGET_ESP32S3   // the S31 has a USB port of its own for each
        // The PHY switch lives in the RTC domain and survives a software restart: after
        // running as a speaker it would still point at the (now idle) USB-OTG controller
        // and the PROG port would vanish. Hand it back to the USB serial/JTAG unit.
        CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL);
#endif
        ESP_LOGI(TAG, "off");
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    set_usb_strings();
    uac_device_config_t cfg = {
        .output_cb = on_output,
        .set_mute_cb = on_mute,
        .set_volume_cb = on_volume,
    };
    esp_err_t err = uac_device_init(&cfg);
    if (err != ESP_OK) {
        return err;
    }
    const esp_timer_create_args_t args = {.callback = watchdog, .name = "usb_audio"};
    esp_timer_handle_t t;
    ESP_ERROR_CHECK(esp_timer_create(&args, &t));
    ESP_ERROR_CHECK(esp_timer_start_periodic(t, 100 * 1000));
    s_started = true;
    ESP_LOGI(TAG, "USB speaker on the PROG port: 44.1/%d kHz, %d-bit stereo",
             CONFIG_UAC_SAMPLE_RATE / 1000, CONFIG_UAC_BIT_RESOLUTION);
    return ESP_OK;
}
