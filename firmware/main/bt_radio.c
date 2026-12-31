#include "bluetooth.h"

#if CONFIG_ARIA_BLUETOOTH

#include "bt_radio.h"

#if !CONFIG_ARIA_RADIO                 // the chip's own

#include "esp_bt.h"
#include "esp_check.h"
#include "net.h"

static const char *TAG = "bt radio";

bool bt_radio_there(void)
{
    return true;
}

void bt_radio_prepare(void)
{
}

esp_err_t bt_radio_up(void)
{
    static bool released;
    if (!released) {
        esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
        released = true;
    }
    net_share_antenna(true);           // or the Wi-Fi driver aborts
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_bt_controller_init(&cfg), TAG, "init");
    return esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
}

void bt_radio_down(void)
{
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) esp_bt_controller_disable();
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_INITED) esp_bt_controller_deinit();
    net_share_antenna(false);
}

bool bt_radio_lost(void)
{
    return false;
}

void bt_radio_revive(void)
{
}

void bt_radio_avoid_wifi(void)         // it knows
{
}

const char *bt_radio_note(void)
{
    return "";
}

#else                                  // an ESP32 beside it

#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_bluedroid_hci.h"
#include "esp_check.h"
#include "esp_gap_bt_api.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "psram_task.h"
#include "hci_h4.h"
#include "radio_flash.h"
#include "../radio/main/radio_proto.h"

static const char *TAG = "bt radio";

#define HCI          UART_NUM_1
#define SAY          UART_NUM_2        // hears "aria-radio 1"; also used for programming
// Of the 128 bytes the UART holds: when we fetch them, and when the ESP32 has to wait. With the driver's 120 for the first it had to
// wait in every packet, and when a single byte was left after that, it came wrong one time in five: a hole in the music.
#define FETCH_AT     60
#define WAIT_AT      120
#define HELLO_MS     2500              // from the reset; the ESP32 needs about 0.6 s, the first time a second more
#define STUCK_MS     1000              // it does not take what we send

extern const uint8_t s_image[] asm("_binary_radio_img_start");

static esp_bluedroid_hci_driver_callbacks_t s_host;
static h4_t *s_in;
static h4_links_t s_links;
static TaskHandle_t s_task;
static volatile bool s_open, s_lost;
static volatile uint32_t s_sending_since;    // ms, 0 = not
static const char *volatile s_note = "";
static bool s_tried;                   // to program it: once per start is enough

static void enable(bool on)            // both lines are only ever pulled down: they have pull-ups at the ESP32
{
    gpio_set_level(CONFIG_ARIA_RADIO_EN_GPIO, on);
}

static void open_drain(int gpio)
{
    gpio_set_level(gpio, 1);
    gpio_set_direction(gpio, GPIO_MODE_INPUT_OUTPUT_OD);
}

bool bt_radio_there(void)
{
    static int there = -1;
    if (there < 0) {
        // EN has a pull-up of 10k on every devkit, far stronger than the pull-down in this chip
        const gpio_num_t en = CONFIG_ARIA_RADIO_EN_GPIO;
        gpio_reset_pin(en);
        gpio_set_direction(en, GPIO_MODE_INPUT);
        gpio_set_pull_mode(en, GPIO_PULLDOWN_ONLY);
        vTaskDelay(pdMS_TO_TICKS(50));
        there = gpio_get_level(en);
        if (there) {
            gpio_set_pull_mode(en, GPIO_FLOATING);
            gpio_reset_pin(CONFIG_ARIA_RADIO_IO0_GPIO);
            open_drain(CONFIG_ARIA_RADIO_IO0_GPIO);
            open_drain(en);
            enable(false);             // quiet until it is needed
        }
        ESP_LOGI(TAG, "%s", there ? "ESP32 found" : "no ESP32");
    }
    return there;
}

// ---- its second line ----------------------------------------------------------------

static esp_err_t listen(int tx, int rx)
{
    static bool installed;
    if (!installed) {
        const uart_config_t cfg = {.baud_rate = RADIO_SAY_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                                   .stop_bits = UART_STOP_BITS_1, .source_clk = UART_SCLK_DEFAULT};
        ESP_RETURN_ON_ERROR(uart_driver_install(SAY, 512, 0, 0, NULL, 0), TAG, "UART");
        ESP_RETURN_ON_ERROR(uart_param_config(SAY, &cfg), TAG, "UART");
        installed = true;
    }
    // Two of the lines come from the ESP32: hold still where it may be the one that talks
    gpio_reset_pin(CONFIG_ARIA_RADIO_BOOT_TX_GPIO);
    return uart_set_pin(SAY, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

static int heard_version(int ms)       // 0 = nothing
{
    static char line[32];
    static size_t n;
    char c;
    while (uart_read_bytes(SAY, &c, 1, pdMS_TO_TICKS(ms)) == 1) {
        if (c != '\n') {
            if (n < sizeof(line) - 1) line[n++] = c;
            continue;
        }
        line[n] = '\0';
        n = 0;
        const char *v = strstr(line, RADIO_HELLO_ANY);
        if (v) return atoi(v + strlen(RADIO_HELLO_ANY));
    }
    return 0;
}

static int restart(void)               // its version, 0 if it does not start
{
    if (listen(UART_PIN_NO_CHANGE, CONFIG_ARIA_RADIO_SAY_GPIO) != ESP_OK) return 0;
    enable(false);
    vTaskDelay(pdMS_TO_TICKS(20));
    uart_flush_input(SAY);
    enable(true);
    return heard_version(HELLO_MS);
}

// ---- a new program for it -----------------------------------------------------------

static void port_write(const uint8_t *data, size_t len)
{
    uart_write_bytes(SAY, data, len);
}

static int port_read(uint8_t *data, size_t len, uint32_t ms)
{
    // What is there, or one byte as soon as it comes
    size_t there = 0;
    uart_get_buffered_data_len(SAY, &there);
    const int n = uart_read_bytes(SAY, data, there > len ? len : there ? there : 1, pdMS_TO_TICKS(ms));
    return n > 0 ? n : 0;
}

static bool program(void)
{
    ESP_LOGI(TAG, "giving the ESP32 its program");
    s_note = "The Bluetooth chip gets its program. This takes about a minute.";
    radio_flash_t did = RADIO_NO_LOADER;
    if (listen(CONFIG_ARIA_RADIO_BOOT_TX_GPIO, CONFIG_ARIA_RADIO_BOOT_RX_GPIO) == ESP_OK) {
        enable(false);
        gpio_set_level(CONFIG_ARIA_RADIO_IO0_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        enable(true);
        vTaskDelay(pdMS_TO_TICKS(200));            // it says what it is first
        uart_flush_input(SAY);
        const radio_port_t port = {.write = port_write, .read = port_read};
        did = radio_flash(&port, (const radio_image_t *)s_image, NULL);
        enable(false);
        gpio_set_level(CONFIG_ARIA_RADIO_IO0_GPIO, 1);
    }
    listen(UART_PIN_NO_CHANGE, CONFIG_ARIA_RADIO_SAY_GPIO);
    ESP_LOGI(TAG, "%s", did == RADIO_FLASHED ? "done" : did == RADIO_WAS_THERE ? "it had it already" : did == RADIO_NO_LOADER ? "no answer" : "failed");
    s_note = did == RADIO_FLASHED ? "" : did == RADIO_NO_LOADER
           ? "The Bluetooth chip cannot be programmed. Check the wire from its GPIO 0 to IO0, or program it over its own USB."
           : "The Bluetooth chip does not start.";
    return did == RADIO_FLASHED;
}

static bool ready(void)                // runs, if possible with the newest program
{
    int version = restart();
    if (version != RADIO_VERSION && !s_tried) {
        s_tried = true;
        program();
        const int now = restart();
        if (now) version = now;
    }
    if (version) {
        s_note = "";                   // an older one speaks the same language
        ESP_LOGI(TAG, "radio version %d", version);
    }
    return version;
}

void bt_radio_prepare(void)
{
    if (bt_radio_there()) ready();
    enable(false);
}

// ---- the stack's line ---------------------------------------------------------------

static void lost(const char *why)      // from hci_task
{
    if (s_lost) return;
    ESP_LOGE(TAG, "radio lost: %s", why);
    // Bluedroid cannot be taken down while it believes in a connection: it waits for its end, and then crashes
    uint8_t ended[7];
    while (h4_links_end(&s_links, ended)) {
        if (s_host.notify_host_recv) s_host.notify_host_recv(ended, sizeof(ended));
    }
    s_lost = true;
    uart_set_hw_flow_ctrl(HCI, UART_HW_FLOWCTRL_DISABLE, 0);   // or a sender would wait for ever
    bluetooth_wake();
}

static uint32_t now_ms(void)
{
    return esp_timer_get_time() / 1000 | 1;
}

static void hci_task(void *arg)
{
    uint8_t some[256];
    while (s_open) {
        if (s_lost) {                  // hands off: bt_radio_revive() needs the line, and being more urgent we would never let it have it
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        size_t there = 0;
        uart_get_buffered_data_len(HCI, &there);
        const int n = uart_read_bytes(HCI, some, there > sizeof(some) ? sizeof(some) : there ? there : 1, pdMS_TO_TICKS(100));
        for (int at = 0; at < n && !s_lost;) {
            at += h4_feed(s_in, some + at, n - at);
            if (s_in->broken) {
                lost("nonsense");
            } else if (!h4_missing(s_in)) {
                h4_links_note(&s_links, s_in->packet, s_in->len);
                if (s_host.notify_host_recv) s_host.notify_host_recv(s_in->packet, s_in->len);
                s_in->len = 0;
            }
        }
        const uint32_t since = s_sending_since;
        if (since && now_ms() - since > STUCK_MS) lost("takes nothing");
        // It says hello only when it starts
        if (!s_lost && heard_version(0)) lost("started again");
    }
    s_task = NULL;
    psram_task_end();
}

static void hci_send(uint8_t *data, uint16_t len)
{
    if (!s_open || s_lost) return;
    s_sending_since = now_ms();
    uart_write_bytes(HCI, data, len);
    s_sending_since = 0;
}

static bool hci_can_send(void)
{
    return true;
}

static esp_err_t hci_register(const esp_bluedroid_hci_driver_callbacks_t *host)
{
    s_host = *host;
    return ESP_OK;
}

static esp_err_t line_up(void)
{
    const uart_config_t cfg = {.baud_rate = RADIO_HCI_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1,
                               .flow_ctrl = UART_HW_FLOWCTRL_CTS_RTS, .rx_flow_ctrl_thresh = WAIT_AT, .source_clk = UART_SCLK_DEFAULT};
    if (!s_in) s_in = heap_caps_malloc(sizeof(*s_in), MALLOC_CAP_SPIRAM);
    if (!s_in) return ESP_ERR_NO_MEM;
    memset(s_in, 0, sizeof(*s_in));
    ESP_RETURN_ON_ERROR(uart_driver_install(HCI, 2048, 2048, 0, NULL, 0), TAG, "HCI");
    ESP_RETURN_ON_ERROR(uart_param_config(HCI, &cfg), TAG, "HCI");
    ESP_RETURN_ON_ERROR(uart_set_rx_full_threshold(HCI, FETCH_AT), TAG, "HCI");
    return uart_set_pin(HCI, CONFIG_ARIA_RADIO_TX_GPIO, CONFIG_ARIA_RADIO_RX_GPIO, CONFIG_ARIA_RADIO_RTS_GPIO, CONFIG_ARIA_RADIO_CTS_GPIO);
}

// Does it wait when we say so? If that wire is missing music still plays, but every few minutes bytes get lost and all has to start again.
static void check_wait_line(void)
{
    static const uint8_t ask[] = {1, 0x09, 0x10, 0};               // for its address
    uint8_t answer[13];
    uart_set_hw_flow_ctrl(HCI, UART_HW_FLOWCTRL_CTS, 0);
    uart_set_rts(HCI, 0);
    uart_flush_input(HCI);
    uart_write_bytes(HCI, ask, sizeof(ask));
    const int early = uart_read_bytes(HCI, answer, sizeof(answer), pdMS_TO_TICKS(50));
    uart_set_rts(HCI, 1);
    if (early < (int)sizeof(answer)) uart_read_bytes(HCI, answer, sizeof(answer) - (early > 0 ? early : 0), pdMS_TO_TICKS(100));
    uart_set_hw_flow_ctrl(HCI, UART_HW_FLOWCTRL_CTS_RTS, WAIT_AT);
    if (early <= 0) return;
    s_note = "The Bluetooth chip does not wait when it is told to, so music will stop now and then. Check the wire from its GPIO 26.";
    ESP_LOGE(TAG, "%s", s_note);
}

esp_err_t bt_radio_up(void)
{
    static const esp_bluedroid_hci_driver_operations_t ops = {.send = hci_send, .check_send_available = hci_can_send, .register_host_callback = hci_register};
    if (!bt_radio_there()) return ESP_ERR_NOT_FOUND;
    ESP_RETURN_ON_ERROR(line_up(), TAG, "line");       // before the ESP32 starts, so that it sees a quiet line
    if (!ready()) return ESP_ERR_TIMEOUT;
    check_wait_line();
    uart_flush_input(HCI);
    memset(&s_links, 0, sizeof(s_links));
    s_lost = false;
    s_sending_since = 0;
    s_open = true;
    // As urgent as the stack it feeds. Never writes flash, so its stack is in PSRAM.
    if (xTaskCreatePinnedToCoreWithCaps(hci_task, "bt_hci", 4096, NULL, 19, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        s_open = false;
        return ESP_ERR_NO_MEM;
    }
    return esp_bluedroid_attach_hci_driver(&ops);
}

void bt_radio_down(void)
{
    esp_bluedroid_detach_hci_driver();
    s_open = false;
    while (s_task) vTaskDelay(pdMS_TO_TICKS(10));
    memset(&s_host, 0, sizeof(s_host));
    if (uart_is_driver_installed(HCI)) uart_driver_delete(HCI);
    enable(false);
    s_lost = false;
}

bool bt_radio_lost(void)
{
    return s_lost;
}

void bt_radio_revive(void)
{
    // The old packets are gone, but the stack only wants answers to what it asks from now on
    if (!restart()) ESP_LOGE(TAG, "does not start again");
    s_in->len = 0;
    s_in->broken = false;
    uart_flush_input(HCI);
    uart_set_hw_flow_ctrl(HCI, UART_HW_FLOWCTRL_CTS_RTS, WAIT_AT);
    s_lost = false;
}

void bt_radio_avoid_wifi(void)
{
    static uint8_t told[10];
    uint8_t channel = 0, map[10];
    wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
    if (esp_wifi_get_channel(&channel, &second) != ESP_OK) channel = 0;
    afh_channels(channel, second == WIFI_SECOND_CHAN_ABOVE ? 1 : second == WIFI_SECOND_CHAN_BELOW ? -1 : 0, map);
    if (!memcmp(told, map, sizeof(map))) return;
    if (esp_bt_gap_set_afh_channels(map) != ESP_OK) return;
    memcpy(told, map, sizeof(map));
    ESP_LOGI(TAG, "keeps away from Wi-Fi channel %d", channel);
}

const char *bt_radio_note(void)
{
    return s_note;
}

#endif
#endif
