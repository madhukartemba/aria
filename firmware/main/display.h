#pragma once

#include "esp_err.h"

// 0.91" OLED (SSD1306, 128x32) on I2C. Returns an error if none answers; the speaker works without it.
esp_err_t display_start(void);
