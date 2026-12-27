#include "i2c_bus.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "sdkconfig.h"

static const char *TAG = "i2c";

static const uint8_t KNOWN[] = {0x3c, 0x3d, 0x10, 0x23};   // display (two addresses), VEML7700, BH1750
static i2c_master_bus_handle_t s_bus;
static bool s_tried;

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

static i2c_master_bus_handle_t open_bus(int sda, int scl)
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
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&cfg, &bus) != ESP_OK) {
        return NULL;
    }
    for (int turn = 0; turn < 2; turn++) {
        for (size_t i = 0; i < sizeof(KNOWN); i++) {
            if (i2c_master_probe(bus, KNOWN[i], 20) == ESP_OK) {
                return bus;
            }
            i2c_master_bus_reset(bus);   // after a try with swapped lines the display misses the next one
        }
    }
    i2c_del_master_bus(bus);
    gpio_reset_pin(sda);
    gpio_reset_pin(scl);
    return NULL;
}

i2c_master_bus_handle_t i2c_bus_get(void)
{
    if (s_tried) {
        return s_bus;
    }
    s_tried = true;
    const int sda = CONFIG_ARIA_I2C_SDA_GPIO, scl = CONFIG_ARIA_I2C_SCL_GPIO;
    s_bus = open_bus(sda, scl);
    if (!s_bus && (s_bus = open_bus(scl, sda))) {
        ESP_LOGW(TAG, "SDA and SCL are swapped: SDA is on GPIO %d, SCL on GPIO %d", scl, sda);
    }
    if (!s_bus) {
        ESP_LOGW(TAG, "nothing on GPIO %d and %d", sda, scl);
    }
    return s_bus;
}

bool i2c_bus_has(uint8_t address)
{
    if (!i2c_bus_get()) {
        return false;
    }
    for (int i = 0; i < 2; i++) {
        if (i2c_master_probe(s_bus, address, 20) == ESP_OK) {
            return true;
        }
        i2c_master_bus_reset(s_bus);
    }
    return false;
}
