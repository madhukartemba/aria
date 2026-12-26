#pragma once

#include "esp_err.h"

// An optional knob on the board's wire holes (EC11 with push switch). Turning = volume; pressing once = play/pause, twice =
// next, three times = previous, holding = a phone can be paired over Bluetooth. Without a knob nothing happens.
esp_err_t knob_start(void);
