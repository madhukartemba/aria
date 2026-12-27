// Is a freshly soldered Aria board (hardware/s31) all right? Tests itself at every start, then offers tests that need a
// person. Talks on the USB-C socket (as a serial port), on the UART connector and on the test pads J- and J+, whichever
// works. The power light says the same: blue = busy, green = all passed, red = something failed. How to use it:
// hardware/s31/FIRST_POWER.md. Limits marked "calculated" were never compared with a real board.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_pdm.h"
#include "driver/i2s_std.h"
#include "driver/touch_sens.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_chip_info.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_psram.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pins.h"
#include "joints.h"
#include "nvs_flash.h"
#include "screen.h"
#include "sound.h"
#include "spdif.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_default_config.h"
#include "tusb.h"

#define RATE        48000
#define TONE_HZ     1000                 // 48 frames per wave
#define CHUNK       480                  // frames, 10 ms

// ---- talking ----------------------------------------------------------------------

static bool s_usb_port, s_jtag_port, s_uart_port;

static void send(const char *text, size_t len)
{
    if (s_uart_port) uart_write_bytes(UART_NUM_0, text, len);
    if (s_jtag_port && usb_serial_jtag_is_connected()) usb_serial_jtag_write_bytes(text, len, pdMS_TO_TICKS(20));
    if (s_usb_port && tud_cdc_connected()) {
        const int64_t end = esp_timer_get_time() + 200000;   // a program that opened the port but does not read must not stop us
        while (len && esp_timer_get_time() < end) {
            const size_t n = tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, (const uint8_t *)text, len);
            text += n;
            len -= n;
            tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0);
            if (len) vTaskDelay(1);
        }
    }
}

static void __attribute__((format(printf, 1, 2))) say(const char *format, ...)
{
    char in[256], out[300];
    va_list args;
    va_start(args, format);
    vsnprintf(in, sizeof(in), format, args);
    va_end(args);
    size_t n = 0;
    for (const char *p = in; *p && n < sizeof(out) - 2; p++) {
        if (*p == '\n') out[n++] = '\r';
        out[n++] = *p;
    }
    send(out, n);
}

static int key(void)                     // 0 = none
{
    uint8_t c;
    size_t n = 0;
    if (s_uart_port && uart_read_bytes(UART_NUM_0, &c, 1, 0) == 1) return c;
    if (s_jtag_port && usb_serial_jtag_read_bytes(&c, 1, 0) == 1) return c;
    if (s_usb_port && tinyusb_cdcacm_read(TINYUSB_CDC_ACM_0, &c, 1, &n) == ESP_OK && n == 1) return c;
    return 0;
}

static int wait_key(void)
{
    int c;
    while (!(c = key())) vTaskDelay(pdMS_TO_TICKS(20));
    return c;
}

// ---- results ----------------------------------------------------------------------

typedef enum { FAILED, PASSED, LOOK } verdict_t;       // LOOK: cannot be decided without a person

static struct {
    const char *name;
    verdict_t verdict;
    char text[160];
} s_results[24];
static int s_count;

static void __attribute__((format(printf, 3, 4))) result(const char *name, verdict_t verdict, const char *format, ...)
{
    if (s_count == sizeof(s_results) / sizeof(s_results[0])) return;
    s_results[s_count].name = name;
    s_results[s_count].verdict = verdict;
    va_list args;
    va_start(args, format);
    vsnprintf(s_results[s_count++].text, sizeof(s_results[0].text), format, args);
    va_end(args);
}

static int failures(void)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) n += s_results[i].verdict == FAILED;
    return n;
}

static void report(void)
{
    static const char *const words[] = {"FAIL", "ok  ", "look"};
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    say("\n==== Aria board test, board %02X%02X ====\n", mac[4], mac[5]);
    for (int i = 0; i < s_count; i++) say("%s  %-13s %s\n", words[s_results[i].verdict], s_results[i].name, s_results[i].text);
    const int bad = failures();
    if (bad) say("---- %d FAILED ----\n", bad);
    else say("---- nothing failed; now the tests by hand ----\n");
}

// ---- pins ----------------------------------------------------------------------

static void pin_mode(int gpio, pin_mode_t mode)
{
    if (mode == MODE_LOW || mode == MODE_HIGH) {
        gpio_set_pull_mode(gpio, GPIO_FLOATING);
        gpio_set_drive_capability(gpio, GPIO_DRIVE_CAP_1);   // about 10 mA into a short, for some milliseconds
        gpio_set_level(gpio, mode == MODE_HIGH);
        gpio_set_direction(gpio, GPIO_MODE_INPUT_OUTPUT);
    } else {
        gpio_set_direction(gpio, GPIO_MODE_INPUT);
        gpio_set_pull_mode(gpio, mode == MODE_PULL_UP ? GPIO_PULLUP_ONLY : mode == MODE_PULL_DOWN ? GPIO_PULLDOWN_ONLY : GPIO_FLOATING);
    }
}

static int pin_read(int gpio)
{
    return gpio_get_level(gpio);
}

static void pin_wait(int us)
{
    if (us >= 2000) vTaskDelay(pdMS_TO_TICKS(us / 1000) + 1);
    else esp_rom_delay_us(us);
}

static void test_joints(void)
{
    static fault_t faults[12];
    const int max = sizeof(faults) / sizeof(faults[0]);
    for (int i = 0; i < PIN_COUNT; i++) gpio_reset_pin(PINS[i].gpio);
    const pin_ops_t ops = {pin_mode, pin_read, pin_wait};
    const int n = joints_check(&ops, faults, max);
    if (!n) result("Joints", PASSED, "no bridge found between %d pins, none stuck", PIN_COUNT);
    for (int i = 0; i < n && i < max; i++) {
        const board_pin_t *a = &PINS[faults[i].a], *b = &PINS[faults[i].b];
        switch (faults[i].kind) {
        case FAULT_GROUND: result("Joints", FAILED, "%s (pad %d, GPIO %d) is held at 0 V: bridge to ground, or a button pressed?", a->net, a->pad, a->gpio); break;
        case FAULT_SUPPLY: result("Joints", FAILED, "%s (pad %d, GPIO %d) is held at 3.3 V", a->net, a->pad, a->gpio); break;
        case FAULT_JOINED: result("Joints", FAILED, "%s (pad %d) and %s (pad %d) are joined", a->net, a->pad, b->net, b->pad); break;
        case FAULT_OPEN: result("Joints", FAILED, "%s (pad %d, GPIO %d) does not reach the board: solder it again", a->net, a->pad, a->gpio); break;
        }
    }
}

// The S31's converter counts from -2 to 2 V, half of its pins the other way round. ESP-IDF 6.1 has no calibration for it yet.
static adc_oneshot_unit_handle_t s_adc[2];

static float volts(int gpio)
{
    adc_unit_t unit;
    adc_channel_t channel;
    if (adc_oneshot_io_to_channel(gpio, &unit, &channel) != ESP_OK) return NAN;
    if (!s_adc[unit]) {
        const adc_oneshot_unit_init_cfg_t cfg = {.unit_id = unit};
        if (adc_oneshot_new_unit(&cfg, &s_adc[unit]) != ESP_OK) return NAN;
    }
    const adc_oneshot_chan_cfg_t cfg = {.atten = ADC_ATTEN_DB_0, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_oneshot_config_channel(s_adc[unit], channel, &cfg) != ESP_OK) return NAN;
    int sum = 0, raw;
    for (int i = 0; i < 16; i++) {
        if (adc_oneshot_read(s_adc[unit], channel, &raw) != ESP_OK) return NAN;
        sum += raw;
    }
    return fabsf(sum / 16.0f - 2196) / 1098;
}

static const char *usb_current(float cc)        // with 5.1 kohm to ground, USB-C 2.x
{
    return cc > 1.23f ? "3 A" : cc > 0.66f ? "1.5 A" : cc > 0.2f ? "0.5 A" : "none";
}

static float supply(void)
{
    return volts(47) * 32 / 10;                  // 22 and 10 kohm
}

static void test_supply(void)
{
    const float v = supply(), cc1 = volts(43), cc2 = volts(45);
    result("5 V", v > 4.4f && v < 5.6f ? PASSED : FAILED, "%.2f V (roughly: the converter is not calibrated)", v);
    const bool one = (cc1 > 0.2f) != (cc2 > 0.2f);
    // A plain A-to-C cable has its resistor at one contact too. Neither: no USB-C plug, powered through the UART connector.
    result("USB-C CC", one ? PASSED : LOOK, "CC1 %.2f V, CC2 %.2f V: source offers %s%s", cc1, cc2, usb_current(fmaxf(cc1, cc2)),
           one ? "" : ". One of them should be near 0; turn the plug and compare");
}

static const struct { const char *name; int r, g, b; } LIGHTS[] = {
    {"microphone", 46, 44, 42}, {"source", 51, 54, 50}, {"network", 53, 52, 55}, {"power (back)", 4, 3, 2},
};
#define LIGHT_COUNT 4

static void light(int i, bool r, bool g, bool b)   // on when the pin is low
{
    const int pins[] = {LIGHTS[i].r, LIGHTS[i].g, LIGHTS[i].b};
    const bool on[] = {r, g, b};
    for (int k = 0; k < 3; k++) {
        gpio_reset_pin(pins[k]);
        gpio_set_level(pins[k], !on[k]);
        gpio_set_direction(pins[k], GPIO_MODE_OUTPUT);
    }
}

// The chip's weak pull-down draws a trickle through each light: behind a red one remain about 1.7 V, behind green and blue 1.
// Through an open joint comes nothing. The power light's pins cannot measure.
static void test_lights(void)
{
    char bad[100] = "";
    for (int i = 0; i < 3; i++) {
        const int pins[] = {LIGHTS[i].r, LIGHTS[i].g, LIGHTS[i].b};
        for (int k = 0; k < 3; k++) {
            volts(pins[k]);                       // makes it an analog pin
            gpio_pulldown_en(pins[k]);
            vTaskDelay(2);
            adc_unit_t unit;
            adc_channel_t channel;
            int raw = 2196;
            adc_oneshot_io_to_channel(pins[k], &unit, &channel);
            adc_oneshot_read(s_adc[unit], channel, &raw);
            const float v = fabsf(raw - 2196.0f) / 1098;
            if (v < 0.3f) snprintf(bad + strlen(bad), sizeof(bad) - strlen(bad), " %s %s", LIGHTS[i].name, k == 0 ? "red;" : k == 1 ? "green;" : "blue;");
        }
    }
    if (bad[0]) result("Front lights", FAILED, "no current through:%s", bad);
    else result("Front lights", PASSED, "all nine connected; look at their colours with 'l'");
}

// ---- chip ----------------------------------------------------------------------

static void test_chip(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    result("Chip", PASSED, "revision v%d.%d, %d cores", chip.revision / 100, chip.revision % 100, chip.cores);

    uint32_t flash = 0;
    esp_flash_get_physical_size(NULL, &flash);
    result("Flash", flash == 16 << 20 ? PASSED : FAILED, "%lu MB, 16 expected", (unsigned long)(flash >> 20));

    const size_t ram = esp_psram_is_initialized() ? esp_psram_get_size() : 0;
    size_t size = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) & ~3, bad = 0;
    uint32_t *p = size ? heap_caps_malloc(size, MALLOC_CAP_SPIRAM) : NULL;
    if (p) {
        // Far larger than the cache, so that all of it goes out and comes back. The multiplier makes every word another one.
        for (int turn = 0; turn < 2; turn++) {
            const uint32_t flip = turn ? 0xffffffff : 0;
            for (size_t i = 0; i < size / 4; i++) p[i] = (uint32_t)i * 2654435761u ^ flip;
            for (size_t i = 0; i < size / 4; i++) bad += p[i] != ((uint32_t)i * 2654435761u ^ flip);
            vTaskDelay(1);
        }
        free(p);
    }
    result("PSRAM", ram == 16 << 20 && p && !bad ? PASSED : FAILED, "%u MB, 16 expected; %u MB tested, %u words wrong", (unsigned)(ram >> 20),
           (unsigned)(size >> 20), (unsigned)bad);
}

// ---- display, light sensor ----------------------------------------------------------------------

#define SENSOR 0x10
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_sensor;
static esp_lcd_panel_handle_t s_panel;

static bool sensor_read(uint8_t reg, uint16_t *value)
{
    uint8_t b[2];
    if (!s_sensor || i2c_master_transmit_receive(s_sensor, &reg, 1, b, 2, 50) != ESP_OK) return false;
    *value = b[0] | b[1] << 8;
    return true;
}

static float lux(void)
{
    uint16_t v = 0;
    return sensor_read(0x04, &v) ? v * 0.0672f : NAN;   // gain 1, 100 ms
}

static void test_i2c(void)
{
    const i2c_master_bus_config_t cfg = {
        .i2c_port = -1, .sda_io_num = 57, .scl_io_num = 56, .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
    };
    if (i2c_new_master_bus(&cfg, &s_bus) != ESP_OK) {
        result("I2C", FAILED, "the bus does not start");
        return;
    }
    i2c_master_bus_reset(s_bus);
    uint16_t id = 0;
    if (i2c_master_probe(s_bus, SENSOR, 50) == ESP_OK) {
        const i2c_device_config_t dev = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = SENSOR, .scl_speed_hz = 400000};
        i2c_master_bus_add_device(s_bus, &dev, &s_sensor);
        const uint8_t on[] = {0x00, 0x00, 0x00};       // gain 1, 100 ms, on
        i2c_master_transmit(s_sensor, on, sizeof(on), 50);
        vTaskDelay(pdMS_TO_TICKS(250));
        sensor_read(0x07, &id);
    }
    if ((id & 0xff) == 0x81) result("Light sensor", PASSED, "%.0f lux; cover it and see with 'j'", lux());
    else result("Light sensor", FAILED, s_sensor ? "answers, but is no VEML7700 (%04x)" : "no answer at 0x10", id);

    int address = 0;
    for (int a = 0x3c; a <= 0x3d && !address; a++) {
        if (i2c_master_probe(s_bus, a, 50) == ESP_OK) address = a;
    }
    if (!address) {
        result("Display", LOOK, "no answer: not connected yet, or SDA and SCL crossed, or no supply");
        return;
    }
    esp_lcd_panel_io_handle_t io;
    const esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = address, .scl_speed_hz = 400000, .control_phase_bytes = 1, .dc_bit_offset = 6,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8, .transaction_timeout_ms = 100,
    };
    esp_lcd_panel_ssd1306_config_t ssd1306 = {.height = SCREEN_H, .contrast = 128};
    const esp_lcd_panel_dev_config_t panel = {.bits_per_pixel = 1, .reset_gpio_num = -1, .vendor_config = &ssd1306};
    if (esp_lcd_new_panel_io_i2c(s_bus, &io_cfg, &io) != ESP_OK || esp_lcd_new_panel_ssd1306(io, &panel, &s_panel) != ESP_OK ||
        esp_lcd_panel_reset(s_panel) != ESP_OK || esp_lcd_panel_init(s_panel) != ESP_OK || esp_lcd_panel_disp_on_off(s_panel, true) != ESP_OK) {
        s_panel = NULL;
        result("Display", FAILED, "answers at 0x%02x, but does not start", address);
        return;
    }
    result("Display", PASSED, "answers at 0x%02x; look at the picture with 'd'", address);
}

static void draw(const uint32_t *col)
{
    static uint8_t bytes[SCREEN_W * SCREEN_H / 8];
    for (int p = 0; p < SCREEN_H / 8; p++) {
        for (int x = 0; x < SCREEN_W; x++) bytes[p * SCREEN_W + x] = col[x] >> (8 * p);
    }
    if (s_panel) esp_lcd_panel_draw_bitmap(s_panel, 0, 0, SCREEN_W, SCREEN_H, bytes);
}

static void show_result(void)            // with Aria's own drawing
{
    static screen_out_t out;
    static float bars[SPECTRUM_BARS];
    char title[40];
    const int bad = failures();
    if (bad) snprintf(title, sizeof(title), "%d failed", bad);
    else strcpy(title, "Nothing failed");
    const screen_state_t s = {.playing = true, .source = "Board test", .title = title, .artist = "Board test", .detail = "", .volume = 50,
                              .brightness = 90, .name = "Board test", .ip = "", .setup_ap = "", .bars = bars};
    for (uint32_t now = 0; now < 6000; now += 40) screen_render(&s, now, &out);   // past the start animation
    draw(out.col);
}

static void by_hand_display(void)
{
    if (!s_panel) {
        say("There is no display.\n");
        return;
    }
    uint32_t col[SCREEN_W];
    for (int x = 0; x < SCREEN_W; x++) col[x] = 0xffffffff;
    draw(col);
    say("Every dot is lit? A key goes on.\n");
    wait_key();
    for (int x = 0; x < SCREEN_W; x++) col[x] = x == 0 || x == SCREEN_W - 1 ? 0xffffffff : x < 8 ? 0x800000ff : 0x80000001;
    draw(col);
    say("A frame around the edge, with a filled block at the UPPER LEFT as seen from the front? A key goes on.\n");
    wait_key();
    show_result();
}

// ---- sound ----------------------------------------------------------------------

static i2s_chan_handle_t s_tx, s_rx;
static int32_t s_in[2 * RATE / 4];                  // the latest quarter of a second

static esp_err_t sound_on(void)                     // clocks as in Aria's audio.c
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    chan.dma_desc_num = 6;
    chan.dma_frame_num = 240;
    chan.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan, &s_tx, &s_rx);
    if (err != ESP_OK) return err;
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = 40, .bclk = 37, .ws = 38, .dout = 39, .din = I2S_GPIO_UNUSED},
    };
    cfg.clk_cfg.clk_src = I2S_CLK_SRC_APLL;
    if ((err = i2s_channel_init_std_mode(s_tx, &cfg)) == ESP_OK) {
        cfg.gpio_cfg.mclk = cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
        cfg.gpio_cfg.din = 25;
        err = i2s_channel_init_std_mode(s_rx, &cfg);
    }
    if (err == ESP_OK) err = i2s_channel_enable(s_tx);
    if (err == ESP_OK) err = i2s_channel_enable(s_rx);
    gpio_reset_pin(7);
    gpio_set_direction(7, GPIO_MODE_OUTPUT);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(7, 1);                           // XSMT: sound out of the DAC
    return err;
}

static void sound_off(void)
{
    gpio_set_level(7, 0);
    vTaskDelay(pdMS_TO_TICKS(30));
    i2s_channel_disable(s_rx);
    i2s_channel_disable(s_tx);
    i2s_del_channel(s_rx);
    i2s_del_channel(s_tx);
    s_tx = s_rx = NULL;
}

// Plays a sine (0 = silence) on each side for so long; s_in then holds what came in last.
static bool play(float left_db, float right_db, int ms)
{
    static int32_t wave[2 * CHUNK];
    const float gain[] = {left_db ? powf(10, left_db / 20) : 0, right_db ? powf(10, right_db / 20) : 0};
    for (int i = 0; i < CHUNK; i++) {
        const float v = sinf(2 * (float)M_PI * TONE_HZ * i / RATE);
        for (int c = 0; c < 2; c++) wave[2 * i + c] = (int32_t)(v * gain[c] * 2147483000.0f);
    }
    const size_t total = sizeof(s_in) / sizeof(s_in[0]);
    size_t at = 0, n;
    static int32_t in[2 * CHUNK];
    int chunks = ms * RATE / 1000 / CHUNK;
    const int keep = total / (2 * CHUNK);
    for (; chunks > 0; chunks--) {
        if (i2s_channel_write(s_tx, wave, sizeof(wave), &n, 200) != ESP_OK) return false;
        if (i2s_channel_read(s_rx, in, sizeof(in), &n, 200) != ESP_OK) return false;
        if (chunks <= keep && at + 2 * CHUNK <= total) {
            memcpy(s_in + at, in, sizeof(in));
            at += 2 * CHUNK;
        }
    }
    return true;
}
#define IN_FRAMES ((int)(sizeof(s_in) / sizeof(s_in[0]) / (2 * CHUNK) * CHUNK))

static void test_adc(void)
{
    const bool ok = sound_on() == ESP_OK && play(0, 0, 600);
    if (!ok) result("Line-in chip", FAILED, "the sound clocks do not run");
    else if (!sound_alive(s_in, 2, IN_FRAMES) || !sound_alive(s_in + 1, 2, IN_FRAMES)) {
        result("Line-in chip", FAILED, "U3 sends nothing: pads 20, 22, 23, 25 of the module, 5 V at the chip?");
    } else {
        const float l = sound_level(s_in, 2, IN_FRAMES), r = sound_level(s_in + 1, 2, IN_FRAMES);
        result("Line-in chip", PASSED, "runs; hears %.0f dB left, %.0f dB right (noise, or what is plugged in)", l, r);
    }
    if (s_tx) sound_off();
}

static void by_hand_sound(void)
{
    if (sound_on() != ESP_OK) say("The sound clocks do not run.\n");
    else {
        say("Headphones or a quiet amplifier at LINE OUT. Any key ends it.\n");
        for (int turn = 0; !key(); turn++) {
            const int side = turn % 3;
            say(side == 0 ? "left  " : side == 1 ? "right  " : "both\n");
            play(side != 1 ? -30 : 0, side != 0 ? -30 : 0, 700);
            play(0, 0, 400);
        }
        say("\n");
    }
    if (s_tx) sound_off();
}

// LINE OUT to LINE IN with a cable. Calculated: full scale of the DAC (2.1 Vrms) arrives 1.2 dB below that of the ADC.
#define LOOP_DB   -20.0f
#define LOOP_LOSS 1.2f
static void by_hand_loop(void)
{
    say("Join LINE OUT and LINE IN with a stereo cable, then press a key (q = not now).\n");
    if (wait_key() == 'q') return;
    if (sound_on() != ESP_OK || !play(0, 0, 1000)) {
        say("FAIL  the sound clocks do not run\n");
        if (s_tx) sound_off();
        return;
    }
    const float noise[] = {sound_level(s_in, 2, IN_FRAMES), sound_level(s_in + 1, 2, IN_FRAMES)};
    float heard[2][2];
    for (int side = 0; side < 2; side++) {
        play(side == 0 ? LOOP_DB : 0, side == 1 ? LOOP_DB : 0, 600);
        for (int c = 0; c < 2; c++) heard[side][c] = sound_tone(s_in + c, 2, IN_FRAMES, TONE_HZ, RATE);
    }
    sound_off();
    static const char *const names[] = {"left", "right"};
    for (int side = 0; side < 2; side++) {
        const float same = heard[side][side], other = heard[side][!side], want = LOOP_DB - LOOP_LOSS;
        if (fabsf(same - want) < 3 && other < same - 50) say("ok    %-5s arrives at %.1f dB (calculated: %.1f), %.0f dB less on the other side\n", names[side], same, want, same - other);
        else if (other > same + 20) say("FAIL  %s comes back on the other side: L and R crossed\n", names[side]);
        else if (same < -60) say("FAIL  %s does not come back (%.0f dB): DAC pins 6, 7, the socket, or the ADC's inputs\n", names[side], same);
        else if (other >= same - 50) say("FAIL  %s is also on the other side, only %.0f dB quieter: bridge? (or a mono cable)\n", names[side], same - other);
        else say("FAIL  %s arrives at %.1f dB, %.1f expected: a resistor of the input or a joint\n", names[side], same, want);
        // The S3 with loose wires reached -92 dB, without Wi-Fi. The DAC's own noise is in this one too.
        say("%s  %-5s noise %.0f dB (below -80 expected)\n", noise[side] < -80 ? "ok  " : "FAIL", names[side], noise[side]);
    }
}

static void by_hand_line_in(void)
{
    if (sound_on() != ESP_OK) say("The sound clocks do not run.\n");
    else {
        say("Level at LINE IN. Any key ends it.\n");
        while (!key()) {
            play(0, 0, 300);
            say("\rleft %6.1f dB   right %6.1f dB   ", sound_level(s_in, 2, IN_FRAMES), sound_level(s_in + 1, 2, IN_FRAMES));
        }
        say("\n");
    }
    if (s_tx) sound_off();
}

// ---- microphone ----------------------------------------------------------------------

static i2s_chan_handle_t s_mic;

static esp_err_t mic_on(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    esp_err_t err = i2s_new_channel(&chan, NULL, &s_mic);
    if (err != ESP_OK) return err;
    const i2s_pdm_rx_config_t cfg = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(32000),     // 2.05 MHz for the microphone, which takes 1.0 to 3.25
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),   // left: its SEL is at ground
        .gpio_cfg = {.clk = 24, .din = 23},
    };
    err = i2s_channel_init_pdm_rx_mode(s_mic, &cfg);
    if (err == ESP_OK) err = i2s_channel_enable(s_mic);
    vTaskDelay(pdMS_TO_TICKS(100));                          // it wakes up
    return err;
}

static void mic_off(void)
{
    if (!s_mic) return;
    i2s_channel_disable(s_mic);
    i2s_del_channel(s_mic);
    s_mic = NULL;
}

static bool mic_read(float *level)                           // of 100 ms; false: always the same number
{
    static int16_t pcm[3200];
    static int32_t wide[3200];
    size_t n = 0;
    for (int i = 0; i < 2; i++) i2s_channel_read(s_mic, pcm, sizeof(pcm), &n, 500);   // the first one may be old
    const int count = n / 2;
    if (count < 100) return false;
    for (int i = 0; i < count; i++) wide[i] = pcm[i] * 65536;
    *level = sound_level(wide, 1, count);
    return sound_alive(wide, 1, count);
}

static void test_mic(void)
{
    float level = 0;
    const bool ok = mic_on() == ESP_OK && mic_read(&level);
    result("Microphone", ok ? PASSED : FAILED, ok ? "runs, %.0f dB; clap with 'm'" : "U9 sends nothing (pads 18, 19 of the module)", level);
    mic_off();
}

static void by_hand_mic(void)
{
    if (mic_on() != ESP_OK) say("The microphone's clock does not run.\n");
    else {
        say("Speak and clap: the bar must follow. Any key ends it.\n");
        while (!key()) {
            float level = -96;
            mic_read(&level);
            char bar[41];
            int n = (int)((level + 80) / 2);
            n = n < 0 ? 0 : n > 40 ? 40 : n;
            memset(bar, '#', n);
            bar[n] = 0;
            say("\r%6.1f dB %-40s", level, bar);
        }
        say("\n");
    }
    mic_off();
}

// ---- touch ----------------------------------------------------------------------

// In the board's order TOUCH 1 to 6. Where they are, seen from the front:
static const struct { int gpio; const char *where; } TOUCH[] = {
    {12, "right"}, {13, "inner right"}, {8, "inner left"}, {10, "left"}, {11, "front"}, {9, "back"},
};
#define TOUCH_COUNT 6
static touch_sensor_handle_t s_touch;
static touch_channel_handle_t s_pad[TOUCH_COUNT];

static esp_err_t touch_on(void)
{
    if (s_touch) return ESP_OK;
    touch_sensor_sample_config_t sample[] = {TOUCH_SENSOR_V3_DEFAULT_SAMPLE_CONFIG2(3, 29, 8, 3)};   // the first of Espressif's example
    const touch_sensor_config_t cfg = TOUCH_SENSOR_DEFAULT_BASIC_CONFIG(1, sample);
    esp_err_t err = touch_sensor_new_controller(&cfg, &s_touch);
    const touch_channel_config_t channel = {.active_thresh = {0x7fff}};
    for (int i = 0; i < TOUCH_COUNT && err == ESP_OK; i++) err = touch_sensor_new_channel(s_touch, TOUCH[i].gpio - 6, &channel, &s_pad[i]);
    const touch_sensor_filter_config_t filter = TOUCH_SENSOR_DEFAULT_FILTER_CONFIG();
    if (err == ESP_OK) err = touch_sensor_config_filter(s_touch, &filter);
    if (err == ESP_OK) err = touch_sensor_enable(s_touch);
    if (err == ESP_OK) err = touch_sensor_start_continuous_scanning(s_touch);
    vTaskDelay(pdMS_TO_TICKS(300));
    return err;
}

static uint32_t touch_read(int i)
{
    uint32_t v[TOUCH_SAMPLE_CFG_NUM] = {0};
    if (s_pad[i]) touch_channel_read_data(s_pad[i], TOUCH_CHAN_DATA_TYPE_SMOOTH, v);
    return v[0];
}

static void test_touch(void)
{
    if (touch_on() != ESP_OK) {
        result("Touch", FAILED, "the touch sensor does not start");
        return;
    }
    char text[100] = "";
    bool zero = false;
    for (int i = 0; i < TOUCH_COUNT; i++) {
        const uint32_t v = touch_read(i);
        zero |= !v;
        snprintf(text + strlen(text), sizeof(text) - strlen(text), " %lu", (unsigned long)v);
    }
    // Nobody has measured a good board yet: an open pad should read clearly less than the others
    result("Touch", zero ? FAILED : LOOK, "at rest:%s (TOUCH 1 to 6); press each one with 't'", text);
}

static void by_hand_touch(void)
{
    if (touch_on() != ESP_OK) {
        say("The touch sensor does not start.\n");
        return;
    }
    say("Fingers off...\n");
    vTaskDelay(pdMS_TO_TICKS(1000));
    float rest[TOUCH_COUNT] = {0};
    for (int n = 0; n < 20; n++) {
        for (int i = 0; i < TOUCH_COUNT; i++) rest[i] += touch_read(i) / 20.0f;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    say("Touch the six pads one after the other, with a finger on the bare metal. Any key ends it.\n");
    bool seen[TOUCH_COUNT] = {false};
    int done = 0;
    while (!key() && done < TOUCH_COUNT) {
        int best = 0;
        float change[TOUCH_COUNT];
        for (int i = 0; i < TOUCH_COUNT; i++) {
            change[i] = rest[i] > 0 ? (touch_read(i) / rest[i] - 1) * 100 : 0;
            if (fabsf(change[i]) > fabsf(change[best])) best = i;
        }
        if (fabsf(change[best]) > 5 && !seen[best]) {
            seen[best] = true;
            done++;
            float next = 0;
            for (int i = 0; i < TOUCH_COUNT; i++) if (i != best && fabsf(change[i]) > fabsf(next)) next = change[i];
            say("ok    TOUCH %d, GPIO %d, %s: %+.0f %% (the next one %+.0f %%)\n", best + 1, TOUCH[best].gpio, TOUCH[best].where, change[best], next);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    for (int i = 0; i < TOUCH_COUNT; i++) if (!seen[i]) say("----  TOUCH %d, GPIO %d, %s: not touched, or no contact\n", i + 1, TOUCH[i].gpio, TOUCH[i].where);
}

// ---- lights, buttons, sockets, optical output ----------------------------------------------------------------------

static void result_light(void)
{
    const int bad = failures();
    light(3, bad > 0, bad == 0, false);
}

static void by_hand_lights(void)
{
    static const char *const colours[] = {"red", "green", "blue", "white"};
    say("The lights one after the other, front from left to right, then the back. A key goes on, q ends it.\n");
    for (int i = 0; i < LIGHT_COUNT; i++) {
        for (int c = 0; c < 4; c++) {
            for (int k = 0; k < LIGHT_COUNT; k++) light(k, k == i && (c == 0 || c == 3), k == i && (c == 1 || c == 3), k == i && (c == 2 || c == 3));
            say("%s: %s?\n", LIGHTS[i].name, colours[c]);
            if (wait_key() == 'q') goto end;
        }
    }
end:
    for (int k = 0; k < 3; k++) light(k, false, false, false);
    result_light();
}

static void by_hand_live(void)
{
    static const struct { int gpio; const char *name, *low, *high; } SWITCHES[] = {
        {61, "BOOT", "pressed", "released"}, {20, "knob, push", "pressed", "released"}, {22, "knob, A", "closed", "open"}, {21, "knob, B", "closed", "open"},
        {35, "LINE IN", "no plug", "plug"}, {6, "LINE OUT", "no plug", "plug"},
    };
    enum { N = sizeof(SWITCHES) / sizeof(SWITCHES[0]) };
    int was[N];
    for (int i = 0; i < N; i++) {
        gpio_reset_pin(SWITCHES[i].gpio);                    // input with the chip's pull-up
        was[i] = -1;
    }
    vTaskDelay(pdMS_TO_TICKS(300));                          // 2.2 uF at LINE OUT's switch
    say("Press BOOT, turn the knob, plug and unplug; cover the light sensor. Any key ends it.\n");
    float light_was = NAN;
    for (int n = 0; !key(); n++) {
        for (int i = 0; i < N; i++) {
            const int v = gpio_get_level(SWITCHES[i].gpio);
            if (v != was[i]) say("%-11s %s\n", SWITCHES[i].name, v ? SWITCHES[i].high : SWITCHES[i].low);
            was[i] = v;
        }
        if (n % 50 == 0 && s_sensor) {
            const float l = lux();
            if (isnan(light_was) || fabsf(l - light_was) > 0.3f * light_was + 2) {
                say("%-11s %.0f lux\n", "light", l);
                light_was = l;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static void by_hand_optical(void)
{
    say("Optical output: first the bare light. The red LED glows? A key goes on.\n");
    gpio_reset_pin(0);
    gpio_set_level(0, 0);
    gpio_set_direction(0, GPIO_MODE_OUTPUT);
    wait_key();

    i2s_chan_handle_t tx;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 8;
    chan.dma_frame_num = 480;
    if (i2s_new_channel(&chan, &tx, NULL) != ESP_OK) return;
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(2 * RATE),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = I2S_GPIO_UNUSED, .ws = I2S_GPIO_UNUSED, .dout = 0, .din = I2S_GPIO_UNUSED},
    };
    cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;
    cfg.clk_cfg.clk_src = I2S_CLK_SRC_APLL;
    if (i2s_channel_init_std_mode(tx, &cfg) == ESP_OK && i2s_channel_enable(tx) == ESP_OK) {
        gpio_set_drive_capability(0, GPIO_DRIVE_CAP_3);
        static spdif_t enc;
        static uint32_t block[192 * 4];                      // 192 frames: four waves of 1 kHz
        spdif_init(&enc, RATE);
        for (int i = 0; i < 192; i++) {
            const int32_t v = (int32_t)(sinf(2 * (float)M_PI * TONE_HZ * i / RATE) * 0.03f * 2147483000.0f);
            spdif_frame(&enc, v, v, block + 4 * i);
        }
        say("Now 1 kHz at 48 kHz, quietly, for a receiver with an optical cable. Any key ends it.\n");
        size_t n;
        while (!key()) i2s_channel_write(tx, block, sizeof(block), &n, 200);
        i2s_channel_disable(tx);
    }
    i2s_del_channel(tx);
    gpio_reset_pin(0);
}

static void by_hand_supply(void)
{
    say("Turn the USB-C plug over and back. Any key ends it.\n");
    while (!key()) {
        const float cc1 = volts(43), cc2 = volts(45);
        say("\r5 V: %.2f V   CC1 %.2f V   CC2 %.2f V   source offers %-6s", supply(), cc1, cc2, usb_current(fmaxf(cc1, cc2)));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    say("\n");
}

// ---- Wi-Fi, USB ----------------------------------------------------------------------

static esp_err_t wifi_on(void)
{
    static bool on;
    if (on) return ESP_OK;
    esp_err_t err = nvs_flash_init();                        // the radio's calibration; a new board's is empty
    if (err == ESP_OK) err = esp_netif_init();
    if (err == ESP_OK) err = esp_event_loop_create_default();
    if (err != ESP_OK) return err;
    esp_netif_create_default_wifi_sta();
    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) err = esp_wifi_start();
    on = err == ESP_OK;
    return err;
}

static int wifi_scan(int *best)
{
    uint16_t found = 0, one = 1;
    wifi_ap_record_t ap = {.rssi = -128};
    if (esp_wifi_scan_start(NULL, true) != ESP_OK || esp_wifi_scan_get_ap_num(&found) != ESP_OK) return -1;
    esp_wifi_scan_get_ap_records(&one, &ap);                 // the strongest comes first
    *best = ap.rssi;
    return found;
}

static void test_wifi(void)
{
    int best = -128;
    const esp_err_t err = wifi_on();
    if (err != ESP_OK) {
        result("Wi-Fi", FAILED, "does not start: %s", esp_err_to_name(err));
        return;
    }
    const int n = wifi_scan(&best);
    result("Wi-Fi", n > 0 ? PASSED : FAILED, n > 0 ? "%d networks, the strongest at %d dBm" : "hears no network at all", n, best);
}

static void by_hand_wifi(void)
{
    int best;
    say("The strongest network, again and again: compare with the lid on and off. Any key ends it.\n");
    while (wifi_on() == ESP_OK && !key()) {
        const int n = wifi_scan(&best);
        if (n > 0) say("%d dBm (%d networks)\n", best, n);
        else say("nothing\n");
    }
}

static void test_usb(void)
{
    for (int i = 0; i < 30 && !tud_mounted(); i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (!tud_mounted()) result("USB data", LOOK, "no computer sees the board: a charger, or pads 54 and 55 under the module?");
    else if (tud_speed_get() == TUSB_SPEED_HIGH) result("USB data", PASSED, "a computer sees the board, 480 Mbit/s");
    else result("USB data", LOOK, "works, but only at 12 Mbit/s: an old hub or port, or a bad connection");
}

// ---- all together ----------------------------------------------------------------------

static void ports_on(void)
{
    s_uart_port = uart_driver_install(UART_NUM_0, 1024, 0, 0, NULL, 0) == ESP_OK;
    usb_serial_jtag_driver_config_t jtag = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    s_jtag_port = usb_serial_jtag_driver_install(&jtag) == ESP_OK;
    const tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG();
    const tinyusb_config_cdcacm_t cdc = {.cdc_port = TINYUSB_CDC_ACM_0};
    s_usb_port = tinyusb_driver_install(&usb) == ESP_OK && tinyusb_cdcacm_init(&cdc) == ESP_OK;
}

static void menu(void)
{
    say("\nTests by hand:  l lights   d display   j buttons, plugs, light sensor   t touch\n"
        "                s sound out   c sound out to in, with a cable   i line-in   m microphone\n"
        "                o optical   p supply   w Wi-Fi          r results again   R restart\n");
}

void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_WARN);
    // On a board that has Aria already, the next restart brings it back. On a new one there is no other program: this one stays.
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (other) esp_ota_set_boot_partition(other);

    test_joints();                       // before anything else uses the pins
    light(3, false, false, true);
    ports_on();
    say("\nAria board test is running...\n");
    test_chip();
    test_supply();
    test_lights();
    for (int i = 0; i < 3; i++) light(i, false, false, false);
    test_i2c();
    test_adc();
    test_mic();
    test_touch();
    test_wifi();
    test_usb();
    result_light();
    show_result();
    report();
    menu();

    static const struct { char key; void (*run)(void); } TESTS[] = {
        {'l', by_hand_lights}, {'d', by_hand_display}, {'j', by_hand_live}, {'t', by_hand_touch}, {'s', by_hand_sound}, {'c', by_hand_loop},
        {'i', by_hand_line_in}, {'m', by_hand_mic}, {'o', by_hand_optical}, {'p', by_hand_supply}, {'w', by_hand_wifi},
    };
    for (bool open = tud_cdc_connected();; vTaskDelay(pdMS_TO_TICKS(20))) {
        if (open != tud_cdc_connected()) {
            open = !open;
            if (open) {                  // somebody has just opened the port and missed all of it
                vTaskDelay(pdMS_TO_TICKS(200));
                report();
                menu();
            }
        }
        const int c = key();
        if (c == 'R') esp_restart();
        if (c == 'r') report();
        for (size_t i = 0; i < sizeof(TESTS) / sizeof(TESTS[0]); i++) {
            if (c != TESTS[i].key) continue;
            say("\n");
            TESTS[i].run();
        }
        if (c && c != '\r' && c != '\n') menu();
    }
}
