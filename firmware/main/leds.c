// Status LEDs on the Edgehax S3-PRO: green (GPIO42) = Wi-Fi up, white (GPIO41) = playing.

#include "leds.h"

#include "driver/gpio.h"
#include "sdkconfig.h"

#if !CONFIG_ARIA_RGB_LIGHTS && !CONFIG_ARIA_PIXELS      // else leds_rgb.c or leds_pixels.c

#if CONFIG_ARIA_LED_ACTIVE_LOW
#define LED_LEVEL(on) ((on) ? 0 : 1)
#else
#define LED_LEVEL(on) ((on) ? 1 : 0)
#endif

static void led_setup(int gpio)
{
    if (gpio < 0) {
        return;
    }
    gpio_reset_pin(gpio);
    gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
    gpio_set_level(gpio, LED_LEVEL(false));
}

static void led_set(int gpio, bool on)
{
    if (gpio >= 0) {
        gpio_set_level(gpio, LED_LEVEL(on));
    }
}

void leds_init(void)
{
    led_setup(CONFIG_ARIA_LED_WIFI_GPIO);
    led_setup(CONFIG_ARIA_LED_PLAY_GPIO);
}

void leds_set_wifi(bool on)
{
    led_set(CONFIG_ARIA_LED_WIFI_GPIO, on);
}

void leds_set_playing(bool on)
{
    led_set(CONFIG_ARIA_LED_PLAY_GPIO, on);
}

void leds_start(void)
{
}

#endif
