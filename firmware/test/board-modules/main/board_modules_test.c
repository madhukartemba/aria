// Is a freshly soldered Aria board for ready-made modules (hardware/s3-modules) all right? Tests itself at every start, then
// offers tests that need a person. Talks on both USB-C sockets of the S3-PRO. The front lights say the same: they blink
// slowly when nothing failed, fast when something did. How to use it: hardware/s3-modules/README.md, "Testing it".
// Limits marked "calculated" were never compared with a real board.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "esp_attr.h"
#include "esp_chip_info.h"
#include "esp_cpu.h"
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
#include "hal/gpio_ll.h"
#include "pins.h"
#include "joints.h"
#include "nvs_flash.h"
#include "radio_flash.h"
#include "screen.h"
#include "sound.h"
#include "spdif.h"
#include "touch_row.h"

#define RATE        48000
#define TONE_HZ     1000                 // 48 frames per wave
#define CHUNK       480                  // frames, 10 ms

#define WHITE       41
#define RED         17
#define XSMT        48
#define EN          11
#define IO0         12
#define TO_RX0      14
#define FROM_TX0    3

// ---- talking ----------------------------------------------------------------------

static bool s_jtag_port, s_uart_port;

static void send(const char *text, size_t len)
{
    if (s_uart_port) uart_write_bytes(UART_NUM_0, text, len);
    if (s_jtag_port && usb_serial_jtag_is_connected()) usb_serial_jtag_write_bytes(text, len, pdMS_TO_TICKS(20));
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
    if (s_uart_port && uart_read_bytes(UART_NUM_0, &c, 1, 0) == 1) return c;
    if (s_jtag_port && usb_serial_jtag_read_bytes(&c, 1, 0) == 1) return c;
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
    if (gpio == EN) return;                                  // stays low: the ESP32 must not talk meanwhile
    if (mode == MODE_LOW || mode == MODE_HIGH) {
        gpio_set_pull_mode(gpio, GPIO_FLOATING);
        // Weakly, there may be a short; but a light must not pull its pin down to where it reads as low
        gpio_set_drive_capability(gpio, gpio == WHITE || gpio == RED ? GPIO_DRIVE_CAP_2 : GPIO_DRIVE_CAP_1);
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

static bool pulled_up(int gpio)                              // by something stronger than this chip's own pull-down
{
    pin_mode(gpio, MODE_PULL_DOWN);
    vTaskDelay(pdMS_TO_TICKS(20));
    return gpio_get_level(gpio);
}

static bool held_low(int gpio)
{
    pin_mode(gpio, MODE_PULL_UP);
    vTaskDelay(pdMS_TO_TICKS(20));
    const bool low = !gpio_get_level(gpio);
    pin_mode(gpio, MODE_FLOAT);
    return low;
}

static volatile bool s_blink;
static bool s_esp32;                                         // sits in its sockets

static void open_drain(int gpio, int level)                  // the ESP32's EN and GPIO 0 have pull-ups on its side
{
    gpio_set_level(gpio, level);
    gpio_set_direction(gpio, GPIO_MODE_INPUT_OUTPUT_OD);
}

static void test_joints(void)
{
    static fault_t faults[12];
    const int max = sizeof(faults) / sizeof(faults[0]);
    for (int i = 0; i < PIN_COUNT; i++) gpio_reset_pin(PINS[i].gpio);
    gpio_set_direction(EN, GPIO_MODE_INPUT);
    gpio_set_pull_mode(EN, GPIO_PULLDOWN_ONLY);
    vTaskDelay(pdMS_TO_TICKS(50));
    s_esp32 = gpio_get_level(EN);
    open_drain(EN, 0);

    const pin_ops_t ops = {pin_mode, pin_read, pin_wait};
    const int n = joints_check(&ops, faults, max);
    if (!n) result("Joints", PASSED, "no bridge found between %d pins, none stuck", PIN_COUNT);
    for (int i = 0; i < n && i < max; i++) {
        const board_pin_t *a = &PINS[faults[i].a], *b = &PINS[faults[i].b];
        switch (faults[i].kind) {
        case FAULT_GROUND: result("Joints", FAILED, "GPIO %d (%s) is held at 0 V: bridge to ground or to EN?", a->gpio, a->to); break;
        case FAULT_SUPPLY: result("Joints", FAILED, "GPIO %d (%s) is held at 3.3 V", a->gpio, a->to); break;
        case FAULT_JOINED: result("Joints", FAILED, "GPIO %d (%s) and GPIO %d (%s) are joined", a->gpio, a->to, b->gpio, b->to); break;
        case FAULT_OPEN: result("Joints", FAILED, "GPIO %d reaches no module (%s): plug, GY-302 or the S3-PRO's pin", a->gpio, a->to); break;
        }
    }
}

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
    result("PSRAM", ram == 8 << 20 && p && !bad ? PASSED : FAILED, "%u MB, 8 expected; %u MB tested, %u words wrong", (unsigned)(ram >> 20),
           (unsigned)(size >> 20), (unsigned)bad);
}

// ---- the ESP32 ----------------------------------------------------------------------
// Needs no program in it. Its built-in loader sets and reads its pins for us, so each wire is tried by itself.

#define BOOT_UART   UART_NUM_2

static void port_write(const uint8_t *data, size_t len)
{
    uart_write_bytes(BOOT_UART, data, len);
}

static int port_read(uint8_t *data, size_t len, uint32_t ms)
{
    size_t there = 0;
    uart_get_buffered_data_len(BOOT_UART, &there);
    const int n = uart_read_bytes(BOOT_UART, data, there > len ? len : there ? there : 1, pdMS_TO_TICKS(ms));
    return n > 0 ? n : 0;
}

static const radio_port_t PORT = {port_write, port_read};

static void restart_esp32(bool loader, char *said, size_t size)      // and what it says about itself
{
    open_drain(IO0, !loader);
    open_drain(EN, 0);
    vTaskDelay(pdMS_TO_TICKS(50));
    uart_flush_input(BOOT_UART);
    gpio_set_level(EN, 1);
    const int n = uart_read_bytes(BOOT_UART, said, size - 1, pdMS_TO_TICKS(300));
    said[n > 0 ? n : 0] = '\0';
    for (char *p = said; *p; p++) if (*p < ' ') *p = ' ';
}

// Our pin, its pin, whether it talks to us, the register that makes its pin a plain one
static const struct { uint8_t gpio, its; bool to_us; uint32_t mux; } WIRES[] = {
    {13, 22, false, 0x3ff49080}, {21, 26, false, 0x3ff49028}, {9, 16, false, 0x3ff4904c},
    {47, 23, true, 0x3ff4908c},  {38, 25, true, 0x3ff49024},  {10, 17, true, 0x3ff49050},
};
#define WIRE_COUNT 6
#define ITS_OUT_SET     0x3ff44008
#define ITS_OUT_CLEAR   0x3ff4400c
#define ITS_ENABLE_SET  0x3ff44024
#define ITS_ENABLE_OFF  0x3ff44028
#define ITS_IN          0x3ff4403c
#define ITS_ROUTE(pin)  (0x3ff44530 + 4 * (pin))

static bool its_pin(int pin, bool high)
{
    return radio_write_reg(&PORT, high ? ITS_OUT_SET : ITS_OUT_CLEAR, 1u << pin) && radio_write_reg(&PORT, ITS_ENABLE_SET, 1u << pin);
}

static void test_wires(void)
{
    bool ok = true;
    for (int i = 0; i < WIRE_COUNT; i++) {
        ok &= radio_write_reg(&PORT, WIRES[i].mux, 2 << 12 | 2 << 10 | 1 << 9);      // plain pin, usual strength, can be read
        ok &= radio_write_reg(&PORT, ITS_ROUTE(WIRES[i].its), 0x100);                // follows the register, not some part of the chip
        pin_mode(WIRES[i].gpio, WIRES[i].to_us ? MODE_PULL_DOWN : MODE_LOW);
    }
    char bad[120] = "";
    size_t n = 0;
    for (int i = 0; ok && i < WIRE_COUNT; i++) {
        bool good = true;
        for (int turn = 0; ok && turn < 4; turn++) {
            const bool high = turn & 1;
            if (WIRES[i].to_us) {
                ok = its_pin(WIRES[i].its, high);
                pin_mode(WIRES[i].gpio, high ? MODE_PULL_DOWN : MODE_PULL_UP);       // an open wire would follow these
                vTaskDelay(pdMS_TO_TICKS(3));
                good &= gpio_get_level(WIRES[i].gpio) == high;
                for (int k = 0; high && k < WIRE_COUNT; k++) {                       // nobody else hears it
                    if (k != i && WIRES[k].to_us) good &= !gpio_get_level(WIRES[k].gpio);
                }
            } else {
                uint32_t in = 0;
                pin_mode(WIRES[i].gpio, high ? MODE_HIGH : MODE_LOW);
                ok = radio_read_reg(&PORT, ITS_IN, &in);
                good &= (in >> WIRES[i].its & 1) == high;
                for (int k = 0; high && k < WIRE_COUNT; k++) {
                    if (k != i && !WIRES[k].to_us) good &= !(in >> WIRES[k].its & 1);
                }
            }
        }
        if (WIRES[i].to_us) {
            radio_write_reg(&PORT, ITS_ENABLE_OFF, 1u << WIRES[i].its);
            pin_mode(WIRES[i].gpio, MODE_PULL_DOWN);
        } else pin_mode(WIRES[i].gpio, MODE_LOW);
        if (!good && n < sizeof(bad)) n += snprintf(bad + n, sizeof(bad) - n, "%sGPIO %d to its %d", n ? ", " : "", WIRES[i].gpio, WIRES[i].its);
    }
    for (int i = 0; i < WIRE_COUNT; i++) pin_mode(WIRES[i].gpio, MODE_FLOAT);
    if (!ok) result("ESP32 wires", FAILED, "it stopped answering in the middle");
    else if (n) result("ESP32 wires", FAILED, "%s: open, or joined to another one", bad);
    else result("ESP32 wires", PASSED, "all six for Bluetooth");
}

static void test_esp32(void)
{
    if (!s_esp32) {
        result("ESP32", LOOK, "not in its sockets, or its EN does not reach GPIO %d. Without it there is no Bluetooth", EN);
        return;
    }
    // Before anything drives this wire. The USB chip on the ESP32's board may hold it: see the README
    const bool held = pulled_up(TO_RX0);
    pin_mode(TO_RX0, MODE_FLOAT);
    const uart_config_t cfg = {.baud_rate = 115200, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                               .stop_bits = UART_STOP_BITS_1, .source_clk = UART_SCLK_DEFAULT};
    uart_driver_install(BOOT_UART, 2048, 0, 0, NULL, 0);
    uart_param_config(BOOT_UART, &cfg);
    uart_set_pin(BOOT_UART, TO_RX0, FROM_TX0, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);

    static char said[600];
    restart_esp32(false, said, sizeof(said));
    if (!strstr(said, "boot:0x")) {
        result("ESP32", FAILED, "is there, but says nothing: its TX0 to GPIO %d, or its supply", FROM_TX0);
    } else {
        result("ESP32", PASSED, "starts%s", strstr(said, "invalid header") ? ", empty so far" : "");
        restart_esp32(true, said, sizeof(said));
        if (!strstr(said, "DOWNLOAD") && !strstr(said, "waiting for download")) {
            result("ESP32 GPIO 0", FAILED, "is not pulled low from here: the wire from its BOOT button to IO0");
        } else if (!radio_sync(&PORT)) {
            result("ESP32 RX0", FAILED, "%s", held ? "does not hear us: the USB chip on its board holds RX0 high, see the README"
                                                   : "does not hear us: GPIO 14 to its RX0");
        } else {
            result("ESP32 loader", PASSED, "answers: Aria can program it%s", held ? " (its USB chip pulls at RX0, but weakly enough)" : "");
            test_wires();
        }
    }
    open_drain(EN, 0);                                       // quiet again
    open_drain(IO0, 1);
    uart_driver_delete(BOOT_UART);
    gpio_reset_pin(TO_RX0);
    gpio_reset_pin(FROM_TX0);
}

// ---- display, light sensor ----------------------------------------------------------------------

#define SENSOR 0x23
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_sensor;
static esp_lcd_panel_handle_t s_panel;

static float lux(void)                                       // as Aria sets it: the longest time, the finer mode
{
    uint8_t b[2];
    if (!s_sensor || i2c_master_receive(s_sensor, b, 2, 50) != ESP_OK) return NAN;
    return (b[0] << 8 | b[1]) * (69.0f / 254 / 1.2f / 2);
}

static void test_i2c(void)
{
    const i2c_master_bus_config_t cfg = {
        .i2c_port = -1, .sda_io_num = 15, .scl_io_num = 16, .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&cfg, &s_bus) != ESP_OK) {
        result("I2C", FAILED, "the bus does not start");
        return;
    }
    i2c_master_bus_reset(s_bus);
    bool ok = i2c_master_probe(s_bus, SENSOR, 50) == ESP_OK;
    if (ok) {
        const i2c_device_config_t dev = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = SENSOR, .scl_speed_hz = 400000};
        const uint8_t commands[] = {0x01, 0x40 | 254 >> 5, 0x60 | (254 & 31), 0x11};
        ok = i2c_master_bus_add_device(s_bus, &dev, &s_sensor) == ESP_OK;
        for (int i = 0; ok && i < 4; i++) ok = i2c_master_transmit(s_sensor, &commands[i], 1, 50) == ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(700));
        ok = ok && !isnan(lux());
        if (ok) result("Light sensor", PASSED, "%.0f lux; cover it and see with 'j'", lux());
        else result("Light sensor", FAILED, "answers, but does not measure");
    } else {
        const bool other = i2c_master_probe(s_bus, 0x5c, 50) == ESP_OK;
        result("Light sensor", FAILED, other ? "answers at 0x5c: its ADDR pin is not on GND" : "no answer at 0x23");
    }

    int address = 0;
    for (int a = 0x3c; a <= 0x3d && !address; a++) {
        if (i2c_master_probe(s_bus, a, 50) == ESP_OK) address = a;
    }
    if (!address) {
        result("Display", LOOK, "no answer: not plugged in yet, or its cable has another order (3V3, GND, SDA, SCL)");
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
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 6;
    chan.dma_frame_num = 240;
    chan.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan, &s_tx, &s_rx);
    if (err != ESP_OK) return err;
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = 18, .bclk = 4, .ws = 5, .dout = 6, .din = I2S_GPIO_UNUSED},
    };
    if ((err = i2s_channel_init_std_mode(s_tx, &cfg)) == ESP_OK) {
        cfg.gpio_cfg.mclk = cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
        cfg.gpio_cfg.din = 39;
        err = i2s_channel_init_std_mode(s_rx, &cfg);
    }
    if (err == ESP_OK) err = i2s_channel_enable(s_tx);
    if (err == ESP_OK) err = i2s_channel_enable(s_rx);
    gpio_reset_pin(XSMT);
    gpio_set_direction(XSMT, GPIO_MODE_OUTPUT);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(XSMT, 1);                        // sound out of the DAC
    return err;
}

static void sound_off(void)
{
    gpio_set_level(XSMT, 0);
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
        result("Line-in chip", LOOK, "the PCM1808 sends nothing: left out, or its OUT, SCK, BCK, LRC or supply");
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

// LINE OUT to LINE IN with a cable. Calculated: the DAC's 2.1 Vrms are twice what the ADC takes (3 V from peak to peak).
#define LOOP_DB   -20.0f
#define LOOP_GAIN 5.9f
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
        const float same = heard[side][side], other = heard[side][!side], want = LOOP_DB + LOOP_GAIN;
        if (fabsf(same - want) < 4 && other < same - 45) say("ok    %-5s arrives at %.1f dB (calculated: %.1f), %.0f dB less on the other side\n", names[side], same, want, same - other);
        else if (other > same + 20) say("FAIL  %s comes back on the other side: L and R crossed\n", names[side]);
        else if (same < -60) say("FAIL  %s does not come back (%.0f dB): the DAC's DIN or XSMT, its H3 bridge, a jack, or LIN and RIN\n", names[side], same);
        else if (other >= same - 45) say("FAIL  %s is also on the other side, only %.0f dB quieter: bridge? (or a mono cable)\n", names[side], same - other);
        else say("FAIL  %s arrives at %.1f dB, %.1f expected: another version of a module, or a joint\n", names[side], same, want);
        // With loose wires it was -85 dB. The DAC's own noise is in this one too.
        say("%s  %-5s noise %.0f dB (below -75 expected)\n", noise[side] < -75 ? "ok  " : "FAIL", names[side], noise[side]);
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

// ---- touch, lights ----------------------------------------------------------------------

static const uint8_t TOUCH[ROW_PADS] = {1, 2, 7, 8};

static uint8_t touch_read(void)
{
    uint8_t on = 0;
    for (int i = 0; i < ROW_PADS; i++) on |= gpio_get_level(TOUCH[i]) << i;
    return on;
}

static void test_touch(void)
{
    char open[24] = "", high[24] = "";
    for (int i = 0; i < ROW_PADS; i++) {
        const bool up = pulled_up(TOUCH[i]), low = held_low(TOUCH[i]);       // the board drives its outputs either way
        if (up) sprintf(high + strlen(high), " T%d", i + 1);
        else if (!low) sprintf(open + strlen(open), " T%d", i + 1);
        pin_mode(TOUCH[i], MODE_PULL_DOWN);
    }
    if (!strcmp(open, " T1 T2 T3 T4")) result("Touch", LOOK, "the touch board is not plugged in");
    else if (open[0]) result("Touch", FAILED, "nothing comes from%s: the cable or its plug", open);
    else if (high[0]) result("Touch", LOOK, "touched:%s. If nobody does, its outputs are set to low when touched", high);
    else result("Touch", PASSED, "four outputs, all at rest; touch them with 't'");
}

static void by_hand_touch(void)
{
    say("T1 is on the left as seen from the front, or Aria needs \"Swap left and right\". Tap, swipe, hold; a key ends it.\n");
    static touch_row_t row;
    int before = -1;
    while (!key()) {
        const uint8_t on = touch_read();
        float step;
        const gesture_t g = touch_row_feed(&row, on, esp_timer_get_time() / 1000, &step);
        if (on != before) say("\r   [%c] [%c] [%c] [%c]   ", on & 1 ? '1' : ' ', on & 2 ? '2' : ' ', on & 4 ? '3' : ' ', on & 8 ? '4' : ' ');
        before = on;
        if (g != GESTURE_NONE && g != GESTURE_SLIDE) say("  %s\n", gesture_name(g));
        else if (g == GESTURE_SLIDE) say("%c", step > 0 ? '+' : '-');
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    say("\n");
}

// The three NeoPixels at the front, all the same: red, green, blue. A bit is long and short for 1, short and long for 0, 1.25 us in all.
// By hand and without interrupts for 0.1 ms, since the pin is an ordinary one for the other tests.
static void IRAM_ATTR pixels(uint8_t r, uint8_t g, uint8_t b)
{
    const uint32_t grb = g << 16 | r << 8 | b, us = esp_rom_get_cpu_ticks_per_us(), one = us * 8 / 10, zero = us * 3 / 10, all = us * 125 / 100;
    gpio_set_direction(WHITE, GPIO_MODE_OUTPUT);
    gpio_ll_set_level(&GPIO, WHITE, 0);
    esp_rom_delay_us(300);
    portDISABLE_INTERRUPTS();
    uint32_t start = esp_cpu_get_cycle_count();
    for (int i = 0; i < 3 * 24; i++) {
        const uint32_t high = grb >> (23 - i % 24) & 1 ? one : zero;
        gpio_ll_set_level(&GPIO, WHITE, 1);
        while (esp_cpu_get_cycle_count() - start < high) {}
        gpio_ll_set_level(&GPIO, WHITE, 0);
        while (esp_cpu_get_cycle_count() - start < all) {}
        start += all;
    }
    portENABLE_INTERRUPTS();
    esp_rom_delay_us(300);
}

static void light(int gpio, bool on)
{
    if (gpio == WHITE) {
        pixels(on ? 40 : 0, on ? 40 : 0, on ? 40 : 0);
        return;
    }
    gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
    gpio_set_level(gpio, on);
}

static void by_hand_lights(void)
{
    gpio_reset_pin(RED);
    light(RED, 0);
    static const struct { const char *name; uint8_t r, g, b; } COLORS[] = {{"red", 40, 0, 0}, {"green", 0, 40, 0}, {"blue", 0, 0, 40}, {"white", 40, 40, 40}};
    for (int i = 0; i < 4; i++) {
        pixels(COLORS[i].r, COLORS[i].g, COLORS[i].b);
        say("All three lights at the front are %s? A key goes on.\n", COLORS[i].name);
        wait_key();
    }
    light(WHITE, 0);
    light(RED, 1);
    say("Now only the red one for the optical output? A key goes on.\n");
    wait_key();
    light(RED, 0);
}

static void by_hand_live(void)
{
    say("Cover the hole of the light sensor. Any key ends it.\n");
    while (!key()) {
        say("\r%7.1f lux   ", lux());
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    say("\n");
}

static void by_hand_optical(void)
{
    say("Optical output: first the bare light. The red LED glows? A key goes on.\n");
    gpio_reset_pin(RED);
    gpio_set_level(RED, 1);
    gpio_set_direction(RED, GPIO_MODE_OUTPUT);
    wait_key();

    i2s_chan_handle_t tx;
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    chan.dma_desc_num = 8;
    chan.dma_frame_num = 480;
    if (i2s_new_channel(&chan, &tx, NULL) != ESP_OK) return;
    i2s_std_config_t cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(2 * RATE),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED, .bclk = I2S_GPIO_UNUSED, .ws = I2S_GPIO_UNUSED, .dout = RED, .din = I2S_GPIO_UNUSED},
    };
    cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;
    if (i2s_channel_init_std_mode(tx, &cfg) == ESP_OK && i2s_channel_enable(tx) == ESP_OK) {
        gpio_set_drive_capability(RED, GPIO_DRIVE_CAP_3);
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
    gpio_reset_pin(RED);
}

// ---- Wi-Fi ----------------------------------------------------------------------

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

// ---- all together ----------------------------------------------------------------------

static void menu(void)
{
    say("\nTests by hand:  l lights   d display   j light sensor   t touch   w Wi-Fi\n"
        "                s sound out   c sound out to in, with a cable   i line-in   o optical\n"
        "                e ESP32 again   r or Enter: results again   R restart\n");
}

static void blink_task(void *arg)
{
    for (bool on = false;; on = !on) {
        if (s_blink) light(WHITE, on);
        vTaskDelay(pdMS_TO_TICKS(failures() ? 120 : 800));
    }
}

static void esp32_again(void)
{
    const int from = s_count;
    test_esp32();
    for (int i = from; i < s_count; i++) say("%s  %-13s %s\n", s_results[i].verdict == PASSED ? "ok  " : "FAIL", s_results[i].name, s_results[i].text);
    s_count = from;
}

void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_WARN);
    // On a board that has Aria already, the next restart brings it back. On a new one there is no other program: this one stays.
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    if (other) esp_ota_set_boot_partition(other);

    test_joints();                       // before anything else uses the pins
    s_uart_port = uart_driver_install(UART_NUM_0, 1024, 0, 0, NULL, 0) == ESP_OK;
    usb_serial_jtag_driver_config_t jtag = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    s_jtag_port = usb_serial_jtag_driver_install(&jtag) == ESP_OK;
    say("\nAria board test (S3-PRO and modules) is running...\n");
    test_chip();
    test_esp32();
    test_i2c();
    test_touch();
    test_adc();
    test_wifi();
    show_result();
    report();
    menu();
    s_blink = true;
    xTaskCreate(blink_task, "blink", 2048, NULL, 1, NULL);

    static const struct { char key; void (*run)(void); } TESTS[] = {
        {'l', by_hand_lights}, {'d', by_hand_display}, {'j', by_hand_live}, {'t', by_hand_touch}, {'s', by_hand_sound}, {'c', by_hand_loop},
        {'i', by_hand_line_in}, {'o', by_hand_optical}, {'w', by_hand_wifi}, {'e', esp32_again},
    };
    for (;; vTaskDelay(pdMS_TO_TICKS(20))) {
        const int c = key();
        if (c == 'R') esp_restart();
        if (c == 'r' || c == '\r' || c == '\n') {
            report();
            menu();
        }
        for (size_t i = 0; i < sizeof(TESTS) / sizeof(TESTS[0]); i++) {
            if (c != TESTS[i].key) continue;
            s_blink = false;
            say("\n");
            TESTS[i].run();
            s_blink = true;
            menu();
        }
    }
}
