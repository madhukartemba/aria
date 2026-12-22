// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What the receiver needs from the application's settings; implemented by port.c.

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

static inline bool settings_airplay_v1(void) { return false; }   // both versions are offered
esp_err_t settings_get_device_name(char *out, size_t n);
esp_err_t settings_get_volume(float *db);
esp_err_t settings_set_volume(float db);
static inline void settings_persist_volume(void) {}              // the application does that
