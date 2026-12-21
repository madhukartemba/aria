#pragma once

#include "esp_err.h"

// DLNA / UPnP AV MediaRenderer: SSDP discovery, SOAP control, GENA events.
esp_err_t dlna_start(void);
const char *dlna_state(void);   // UPnP TransportState, e.g. "PLAYING"
