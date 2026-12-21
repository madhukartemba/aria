#pragma once

#include "esp_err.h"

// DLNA / UPnP AV MediaRenderer: SSDP discovery, SOAP control, GENA events.
esp_err_t dlna_start(void);
void dlna_name_changed(void);   // re-announce so controllers refetch friendlyName
const char *dlna_state(void);
// Title / artist / album of the current track from the controller's metadata ("" if none).
void dlna_track(char *title, char *artist, char *album, size_t n);   // UPnP TransportState, e.g. "PLAYING"
