#include "usb_audio.h"

#include <stdio.h>
#include <stdlib.h>
#include "audio.h"
#include "name.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "soc/rtc_cntl_reg.h"
#include "tusb.h"
#include "usb_device_uac.h"

static const char *TAG = "usb_audio";

#define STOPPED_US     (300 * 1000LL)    // no packets this long: the host stopped the stream
#define RELEASE_US     (5 * 1000000LL)   // silence this long: let other sources have the speaker
#define UNBLOCK_US     (1 * 1000000LL)   // after being cut off, wait for this much silence
#define IDLE_CHECK_US  (250 * 1000LL)    // while cut off, how often to look for the speaker freeing up
#define SOUND_LEVEL    8                 // samples within +-8 count as silence

// The host's clock is not ours: keep ~50 ms buffered and drop/repeat single frames.
static const audio_stream_cfg_t USB_CFG = {
    .source = "usb",
    .prebuffer_ms = 50,
    .max_fill_ms = 250,
    .drift_correct = true,
    .sample_rate = CONFIG_UAC_SAMPLE_RATE,
};

static SemaphoreHandle_t s_lock;
static bool s_started;
static uint32_t s_sess;
static int64_t s_last_rx_us, s_last_sound_us, s_last_idle_check_us;
static bool s_blocked;   // another source took over while the host was still playing;
                         // cleared when the host goes quiet or the speaker is idle again

static bool has_sound(const int16_t *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] > SOUND_LEVEL || s[i] < -SOUND_LEVEL) {
            return true;
        }
    }
    return false;
}

// Called by the UAC speaker task with ~1 ms of audio at a time. Must not block: the
// next packet's data lands in the same buffer.
static esp_err_t on_output(uint8_t *buf, size_t len, void *ctx)
{
    int64_t now = esp_timer_get_time();
    bool sound = has_sound((const int16_t *)buf, len / 2);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_last_rx_us = now;
    if (sound) {
        s_last_sound_us = now;
    }
    if (s_sess && !audio_stream_active(s_sess)) {   // newest source won
        s_sess = 0;
        s_blocked = true;
        ESP_LOGI(TAG, "another source took over");
    }
    if (s_blocked && !sound && now - s_last_sound_us > UNBLOCK_US) {
        s_blocked = false;   // the host has gone quiet; the next sound is a new play
    }
    if (s_blocked && sound && now - s_last_idle_check_us > IDLE_CHECK_US) {
        // Whatever took over has finished: fall back to the computer, like a TV
        // returning to its input.
        s_last_idle_check_us = now;
        audio_stats_t st;
        audio_get_stats(&st);
        if (st.state == AUDIO_IDLE) {
            s_blocked = false;
        }
    }
    if (!s_sess && sound && !s_blocked) {
        s_sess = audio_stream_begin(&USB_CFG);
        ESP_LOGI(TAG, "playing");
    }
    if (s_sess) {
        audio_write(s_sess, buf, len, 0);
        if (now - s_last_sound_us > RELEASE_US) {   // stream left open but silent
            audio_stream_end(s_sess);
            s_sess = 0;
            ESP_LOGI(TAG, "silent, released the speaker");
        }
    }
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
        audio_set_volume(volume > 100 ? 100 : (int)volume, true);
    }
}

static void on_mute(uint32_t mute, void *ctx)
{
    if (s_sess && audio_stream_active(s_sess)) {
        audio_set_mute(mute != 0);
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

// The component's USB strings are build-time constants. Computers show the speaker
// interface's name as the output's name (it defaults to "speaker"), so all names are
// the speaker's name; a rename shows after the next plug-in or restart. The serial
// number is the MAC, so a computer with two Arias keeps their settings apart.
extern char const *string_desc_arr[];   // espressif/usb_device_uac tusb/usb_descriptors.c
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
        // The PHY switch lives in the RTC domain and survives a software restart: after
        // running as a speaker it would still point at the (now idle) USB-OTG controller
        // and the PROG port would vanish. Hand it back to the USB serial/JTAG unit.
        CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL);
        ESP_LOGI(TAG, "off (USB serial/JTAG on the PROG port)");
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
    ESP_LOGI(TAG, "USB speaker on the PROG port: %d Hz, 16-bit stereo", CONFIG_UAC_SAMPLE_RATE);
    return ESP_OK;
}
