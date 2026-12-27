#pragma once

#include "esp_err.h"

// How much later than this speaker's DAC its sound is heard, because of what is connected to it
// (an Echo, a TV or a Bluetooth sender delay their line-in). In a group this speaker then plays that
// much earlier than the others; alone it changes nothing. NVS `device`/`delay_ms`.
#define OUTPUT_DELAY_MAX_MS 500

void output_delay_init(void);            // after nvs_flash_init
int output_delay_ms(void);
esp_err_t output_delay_set(int ms);      // saved 2 s after the last change
