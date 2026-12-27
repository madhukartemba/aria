#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "sdkconfig.h"

// Six touch points in a cross on the chip's own touch inputs: tap = play/pause, swipe left/right = previous/next, swipe up/down
// or hold and slide = volume. Off until turned on (NVS): open pins would pick up all sorts of things.
esp_err_t touch_start(void);            // at startup; does nothing while it is off
bool touch_enabled(void);
esp_err_t touch_set_enabled(bool on);   // saved
void touch_set_dry(bool dry);           // recognize gestures, but do nothing about them; not saved
#if CONFIG_ARIA_TOUCH_ROW
// Instead: four pads in a row (touch_row.c). Tap = play/pause, swipe = previous/next, hold on the right or left = louder, quieter.
// On until turned off. "Turned": the board is built in the other way round, so left and right are swapped (saved).
bool touch_turned(void);
esp_err_t touch_set_turned(bool turned);
#endif
// Live readings as JSON, for the test page.
int touch_status_json(char *out, size_t size);
