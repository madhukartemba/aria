// Program of the ESP32 on hardware/s3-modules: it is the S3's Bluetooth radio, since the S3 has no Classic Bluetooth. Espressif's
// controller talks to the stack on the S3 (main/bt_radio.c) in the standard way, HCI over a UART with flow control. What the
// speaker does with Bluetooth is all decided there, so this program hardly ever has to change.
//
// On a second UART it says who it is, so that the S3 knows that it runs and whether it needs a newer one.

#include <string.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_bt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/uart_ll.h"
#include "hal/uhci_ll.h"
#include "nvs_flash.h"
#include "radio_proto.h"

static const char *TAG = "radio";

// GPIO numbers of the devkit; the S3's end is in main/Kconfig.projbuild
#define HCI_TX  23
#define HCI_RX  22
#define HCI_RTS 25
#define HCI_CTS 26
#define SAY_RX  16
#define SAY_TX  17

static void hci_pins(void)
{
    int __DECLARE_RCC_ATOMIC_ENV __attribute__((unused));
    uart_ll_enable_bus_clock(CONFIG_BTDM_CTRL_HCI_UART_NO, true);
    uart_ll_reset_register(CONFIG_BTDM_CTRL_HCI_UART_NO);
    uhci_ll_enable_bus_clock(0, true);
    uhci_ll_reset_register(0);
    ESP_ERROR_CHECK(uart_set_pin(CONFIG_BTDM_CTRL_HCI_UART_NO, HCI_TX, HCI_RX, HCI_RTS, HCI_CTS));
    gpio_pullup_en(HCI_RX);        // quiet while the S3 starts
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();              // the radio's calibration
    if (err != ESP_OK) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    const uart_config_t say = {.baud_rate = RADIO_SAY_BAUD, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE, .stop_bits = UART_STOP_BITS_1};
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_2, 256, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_2, &say));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_2, SAY_TX, SAY_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    hci_pins();
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_BLE));
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));

    // Only now, since the S3 starts talking when it hears this. Never again by itself: a second one means that we crashed.
    static const char hello[] = RADIO_HELLO "\n";
    uart_write_bytes(UART_NUM_2, hello, strlen(hello));
    ESP_LOGI(TAG, "%s", RADIO_HELLO);
}
