#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// Six touch points in a cross on the chip's own touch inputs: tap = play/pause, swipe left/right = previous/next, swipe up/down
// or hold and slide = volume. Off until turned on (NVS): open pins would pick up all sorts of things.
esp_err_t touch_start(void);            // at startup; does nothing while it is off
bool touch_enabled(void);
esp_err_t touch_set_enabled(bool on);   // saved
void touch_set_dry(bool dry);           // recognize gestures, but do nothing about them; not saved
// Live readings as JSON, for the test page.
int touch_status_json(char *out, size_t size);
