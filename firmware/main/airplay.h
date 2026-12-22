#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// AirPlay 1 (RAOP) receiver: RTSP on CONFIG_ARIA_AIRPLAY_PORT, advertised over mDNS
// as _raop._tcp. Call after net_init() (needs mDNS).
esp_err_t airplay_start(void);
void airplay_name_changed(void);    // re-advertise under name_get()
// Name of the sending device, e.g. "Anna's iPhone" ("" if unknown).
void airplay_client_name(char *out, size_t n);
// Current track as told by the sender ("" if it does not say).
void airplay_track(char *title, char *artist, char *album, size_t n);
// Remote control of the current sender. Commands: playpause, nextitem, previtem.
bool airplay_has_remote(void);
esp_err_t airplay_remote(const char *cmd, char *err, size_t err_size);
const char *airplay_client(void);   // sender IP while a session is active, else ""
