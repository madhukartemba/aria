#pragma once
// New firmware from the internet: looks for signed releases, installs them by itself when nobody listens, or at once
// when somebody asks for it, and goes back to the old one if the new one does not work. The rules are in update_core.h.

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "esp_partition.h"

// First thing after NVS: counts the starts of a new firmware, and goes back to the old one after too many.
void update_boot(void);
// It has just installed something by itself, maybe at night: no chime, and the display stays dark.
bool update_quiet_start(void);
// When the web server runs: the new firmware is as good as the old one if it stays like that for a minute.
esp_err_t update_start(void);

// This partition is about to be started for the first time. version "" = came over /ota
void update_try(const esp_partition_t *part, const char *version, bool quiet);

// For the display: percent of an update that somebody waits for, -1 = none. One that comes by itself is not shown,
// since it may be at night.
int update_shown(void);
void update_show(int percent);       // of one over /ota

void update_set_auto(bool on);
void update_check(void);             // now, in the background
esp_err_t update_install(void);      // the newest, now, in the background; ESP_ERR_NOT_FOUND = there is nothing newer

#define UPDATE_JSON_SIZE 3072
void update_json(char *out, size_t n);         // GET /api/update
void update_short_json(char *out, size_t n);   // "update" in /status
