#pragma once

#include "esp_err.h"

// AirPlay 1 (RAOP) receiver: RTSP on CONFIG_WA_AIRPLAY_PORT, advertised over mDNS
// as _raop._tcp. Call after net_init() (needs mDNS).
esp_err_t airplay_start(void);
const char *airplay_client(void);   // sender IP while a session is active, else ""
