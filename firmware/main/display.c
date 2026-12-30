// 0.91" OLED, SSD1306, 128x32, on I2C. Collects what there is to show, lets screen/screen.c draw it
// and sends the part of the picture that changed. Runs on core 0 below everything that handles audio.

#include "display.h"

#include <stdio.h>
#include <string.h>

#include "airplay.h"
#include "audio.h"
#include "dlna.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "name.h"
#include "net.h"
#include "nvs.h"
#include "screen/screen.h"
#include "sdkconfig.h"
#include "transport.h"
#include "update.h"

#define W SCREEN_W
#define H SCREEN_H
#define PAGES (H / 8)
#define FRAME_MS 16          // while something moves: 62 pictures per second
#define STILL_MS 100
#define TEXTS_MS 250         // how often titles and names are looked up

static const char *TAG = "display";

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;

// ---- brightness -----------------------------------------------------------------

#define BRIGHTNESS_DEFAULT 90
static volatile int s_brightness = BRIGHTNESS_DEFAULT;
static int s_saved_brightness = BRIGHTNESS_DEFAULT;
static esp_timer_handle_t s_save_timer;   // also says that there is a display

static void load_brightness(void)
{
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("device", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_u8(h, "brightness", &v) == ESP_OK && v >= 1 && v <= 100) s_brightness = s_saved_brightness = v;
    nvs_close(h);
}

static void save_brightness(void *arg)   // on the timer's task: ours has its stack in PSRAM and must not write flash
{
    int v = s_brightness;
    nvs_handle_t h;
    if (v == s_saved_brightness || nvs_open("device", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, "brightness", v) == ESP_OK && nvs_commit(h) == ESP_OK) s_saved_brightness = v;
    nvs_close(h);
}

bool display_present(void)
{
    return s_save_timer != NULL;
}

int display_get_brightness(void)
{
    return s_brightness;
}

void display_set_brightness(int percent)
{
    s_brightness = percent < 1 ? 1 : percent > 100 ? 100 : percent;
    if (s_save_timer) {
        esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 2000000);
    }
}

static volatile screen_action_t s_action;
static volatile uint32_t s_actions, s_volume_shows, s_wakes;

void display_show_action(display_action_t action)
{
    s_action = (screen_action_t)action;   // same order
    s_actions++;
}

void display_show_volume(void)
{
    s_volume_shows++;
}

void display_wake(void)
{
    s_wakes++;
}

// ---- what there is to show ----------------------------------------------------

static const char *source_name(const char *source)
{
    static const char *const names[][2] = {{"airplay", "AirPlay"}, {"dlna", "DLNA"}, {"usb", "USB"}, {"linein", "Line-in"}, {"tcp", "Network"}, {"phone", "Phone"}, {"sync", "Sync"}};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (!strcmp(source, names[i][0])) return names[i][1];
    }
    return source;
}

static void collect(screen_state_t *s, uint32_t now)
{
    static char title[128], artist[128], album[128], detail[64], name[NAME_MAX_LEN + 1];
    static const char *source = "";
    static uint32_t looked_up, pos_at;
    static transport_t tr;
    audio_stats_t st;
    audio_get_stats(&st);

    if (!looked_up || now - looked_up >= TEXTS_MS || strcmp(source, st.source[0] ? st.source : source)) {
        looked_up = now | 1;
        pos_at = now;
        transport_get(&tr);
        source = st.source[0] ? st.source : tr.source;
        title[0] = artist[0] = detail[0] = '\0';
#if CONFIG_ARIA_AIRPLAY
        if (!strcmp(source, "airplay")) {
            airplay_track(title, artist, album, sizeof(title));
            airplay_client_name(detail, sizeof(detail));
        }
#endif
#if CONFIG_ARIA_DLNA
        if (!strcmp(source, "dlna")) dlna_track(title, artist, album, sizeof(title));
#endif
        if (!detail[0] && st.bits) {
            char khz[8];
            snprintf(khz, sizeof(khz), st.sample_rate % 1000 ? "%.1f" : "%.0f", st.sample_rate / 1000.0);
            snprintf(detail, sizeof(detail), "%u/%s kHz", st.bits, khz);
        }
        name_get(name, sizeof(name));
        s->rssi = net_rssi();
    }
    transport_t now_tr = tr;
    const char *now_source = source;
    static char line_detail[20];
    bool line = transport_only_line(&st, &now_tr);   // the texts above stay those of what is paused
    if (line) {
        now_source = "linein";
        snprintf(line_detail, sizeof(line_detail), st.sample_rate % 1000 ? "24/%.1f kHz" : "24/%.0f kHz", st.sample_rate / 1000.0);
    }
    bool sounding = st.state == AUDIO_PLAYING && st.quiet_ms < 1500;
    s->playing = !st.paused && (st.state == AUDIO_BUFFERING || sounding || (st.state != AUDIO_IDLE && now_tr.playing));
    s->paused = !s->playing && (st.state != AUDIO_IDLE || (now_tr.source[0] && now_tr.prev));
    s->source = s->playing || s->paused ? source_name(now_source) : "";
    s->title = line ? "" : title;
    s->artist = line ? "" : artist;
    s->detail = line ? line_detail : detail;
    s->dur_ms = now_tr.dur_ms;
    s->pos_ms = now_tr.pos_ms + (s->playing ? now - pos_at : 0);
    s->volume = st.volume;
    s->muted = st.muted;
    s->brightness = s_brightness;
    s->actions = s_actions;
    s->action = s_action;
    s->volume_shows = s_volume_shows;
    s->wakes = s_wakes;
    s->update_percent = update_shown();
    s->updating = s->update_percent >= 0;
    s->name = name;
    s->ip = net_ip();
    s->setup_ap = net_setup_ap();
}

// ---- sending ------------------------------------------------------------------

// Sends the smallest rectangle (in pages of 8 rows) that holds all changes. The I2C bus is what limits
// the speed: a full picture takes 12 ms at 400 kHz.
static esp_err_t send_changes(const uint32_t *col, bool all)
{
    static uint32_t shown[W];
    static uint8_t bytes[W * PAGES];
    int x1 = W, x2 = -1;
    uint32_t changed = 0;
    for (int x = 0; x < W; x++) {
        uint32_t d = all ? 0xffffffff : col[x] ^ shown[x];
        if (d) {
            changed |= d;
            if (x < x1) x1 = x;
            x2 = x;
        }
    }
    if (!changed) return ESP_OK;
    int p1 = __builtin_ctz(changed) / 8, p2 = (31 - __builtin_clz(changed)) / 8;
    uint8_t *b = bytes;
    for (int p = p1; p <= p2; p++) {
        for (int x = x1; x <= x2; x++) *b++ = col[x] >> (8 * p);
    }
    esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, x1, p1 * 8, x2 + 1, (p2 + 1) * 8, bytes);
    if (err == ESP_OK) memcpy(shown, col, sizeof(shown));
    return err;
}

static void display_task(void *arg)
{
    static screen_out_t out;
    static float bars[SPECTRUM_BARS];
    static int16_t pcm[SPECTRUM_FRAMES];
    screen_state_t state = {.bars = bars, .quiet = update_quiet_start()};
    bool on = true, all = true;
    uint8_t contrast = 0;
    int64_t start = esp_timer_get_time(), last = start;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        int64_t us = esp_timer_get_time();
        float dt = (us - last) / 1e6f;
        last = us;
        uint32_t now = (us - start) / 1000;
        collect(&state, now);
        bool sound = state.playing && audio_scope_read(pcm, SPECTRUM_FRAMES);
        spectrum_update(sound ? pcm : NULL, audio_get_rate(), dt, bars);
        screen_render(&state, now, &out);

        esp_err_t err = ESP_OK;
        if (out.on && !on) all = true;
        if (out.on) err = send_changes(out.col, all);
        if (err == ESP_OK) all = false;
        if (err == ESP_OK && out.contrast != contrast) {
            err = esp_lcd_panel_io_tx_param(s_io, 0x81, &out.contrast, 1);
            contrast = out.contrast;
        }
        if (err == ESP_OK && out.on != on) {
            err = esp_lcd_panel_io_tx_param(s_io, out.on ? 0xAF : 0xAE, NULL, 0);   // disp_on_off() would wait 100 ms
            on = out.on;
        }
        if (err != ESP_OK) {   // unplugged? set it up again when it is back
            ESP_LOGW(TAG, "the display does not answer");
            do {
                vTaskDelay(pdMS_TO_TICKS(3000));
            } while (esp_lcd_panel_init(s_panel) != ESP_OK || esp_lcd_panel_disp_on_off(s_panel, true) != ESP_OK);
            on = all = true;
            contrast = 0;
            wake = xTaskGetTickCount();
        }
        TickType_t pause = pdMS_TO_TICKS(out.moving ? FRAME_MS : STILL_MS);
        if (xTaskGetTickCount() - wake >= pause) wake = xTaskGetTickCount() - pause + 1;   // late: do not catch up
        vTaskDelayUntil(&wake, pause);
    }
}

// ---- start --------------------------------------------------------------------

// A restart can cut a transfer short: the display then waits in the middle of a byte, holds the data line and
// blocks the bus. Clock it until it lets go, then send a stop.
static void release_bus(int data, int clock)
{
    const int pins[] = {data, clock};
    for (int i = 0; i < 2; i++) {
        gpio_reset_pin(pins[i]);
        gpio_set_level(pins[i], 1);
        gpio_set_direction(pins[i], GPIO_MODE_INPUT_OUTPUT_OD);
        gpio_set_pull_mode(pins[i], GPIO_PULLUP_ONLY);
    }
    esp_rom_delay_us(20);
    for (int i = 0; i < 18; i++) {   // at least a whole byte and its acknowledge
        gpio_set_level(clock, 0);
        esp_rom_delay_us(5);
        gpio_set_level(clock, 1);
        esp_rom_delay_us(5);
        if (i >= 8 && gpio_get_level(data)) break;
    }
    gpio_set_level(clock, 0);
    esp_rom_delay_us(5);
    gpio_set_level(data, 0);
    esp_rom_delay_us(5);
    gpio_set_level(clock, 1);
    esp_rom_delay_us(5);
    gpio_set_level(data, 1);
    esp_rom_delay_us(20);
}

// Opens the bus and returns the display's address, or 0 (then the bus is closed again).
static uint8_t find(int sda, int scl, i2c_master_bus_handle_t *bus)
{
    release_bus(sda, scl);
    const i2c_master_bus_config_t cfg = {
        .i2c_port = -1,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,   // weak; the modules bring their own
    };
    if (i2c_new_master_bus(&cfg, bus) != ESP_OK) {
        return 0;
    }
    for (int i = 0; i < 4; i++) {
        int a = 0x3c + i % 2;
        if (i2c_master_probe(*bus, a, 20) == ESP_OK) {
            return a;
        }
        i2c_master_bus_reset(*bus);   // after a try with swapped lines the display misses the next one
    }
    i2c_del_master_bus(*bus);
    gpio_reset_pin(sda);
    gpio_reset_pin(scl);
    return 0;
}

esp_err_t display_start(void)
{
    const int sda = CONFIG_ARIA_I2C_SDA_GPIO, scl = CONFIG_ARIA_I2C_SCL_GPIO;
    i2c_master_bus_handle_t bus;
    uint8_t address = find(sda, scl, &bus);
    if (!address && (address = find(scl, sda, &bus))) {
        ESP_LOGW(TAG, "SDA and SCL are swapped: SDA is on GPIO %d, SCL on GPIO %d", scl, sda);
    }
    if (!address) {
        ESP_LOGW(TAG, "no display on GPIO %d and %d", sda, scl);
        return ESP_ERR_NOT_FOUND;
    }

    const esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = address,
        .scl_speed_hz = 400000,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .transaction_timeout_ms = 100,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(bus, &io_cfg, &s_io), TAG, "panel IO");
    esp_lcd_panel_ssd1306_config_t ssd1306 = { .height = H, .contrast = 128 };
    const esp_lcd_panel_dev_config_t panel_cfg = {
        .bits_per_pixel = 1,
        .reset_gpio_num = -1,
        .vendor_config = &ssd1306,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ssd1306(s_io, &panel_cfg, &s_panel), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
    static const uint32_t black[W];   // its memory is random after power-on
    ESP_RETURN_ON_ERROR(send_changes(black, true), TAG, "clear");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "on");
    ESP_RETURN_ON_ERROR(audio_scope_enable(), TAG, "scope");
    load_brightness();
    if (xTaskCreatePinnedToCoreWithCaps(display_task, "display", 5120, NULL, 1, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    const esp_timer_create_args_t save = {.callback = save_brightness, .name = "brightness"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&save, &s_save_timer), TAG, "timer");
    ESP_LOGI(TAG, "128x32 display at 0x%02x", address);
    return ESP_OK;
}
