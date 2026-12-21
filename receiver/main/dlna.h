#pragma once

#include "esp_err.h"

// DLNA / UPnP AV MediaRenderer: SSDP discovery, SOAP control, GENA events.
esp_err_t dlna_start(void);
void dlna_name_changed(void);   // re-announce so controllers refetch friendlyName
const char *dlna_state(void);   // UPnP TransportState, e.g. "PLAYING"
