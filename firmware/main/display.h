#pragma once

#include <stdbool.h>
#include "esp_err.h"

// 0.91" OLED (SSD1306, 128x32) on I2C. Returns an error if none answers; the speaker works without it.
esp_err_t display_start(void);
bool display_present(void);
// 1..100; saved 2 s after the last change. The screen lights up to show it.
int display_get_brightness(void);
void display_set_brightness(int percent);
