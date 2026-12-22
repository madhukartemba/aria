#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// AirPlay 1 (RAOP) receiver: RTSP on CONFIG_ARIA_AIRPLAY_PORT, advertised over mDNS
// as _raop._tcp. Call after net_init() (needs mDNS).
esp_err_t airplay_start(void);
void airplay_name_changed(void);    // re-advertise under name_get()
// Remote control of the current sender. Commands: playpause, nextitem, previtem.
bool airplay_has_remote(void);
esp_err_t airplay_remote(const char *cmd, char *err, size_t err_size);
const char *airplay_client(void);   // sender IP while a session is active, else ""
