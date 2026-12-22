#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// DLNA / UPnP AV MediaRenderer: SSDP discovery, SOAP control, GENA events.
esp_err_t dlna_start(void);
void dlna_name_changed(void);   // re-announce so controllers refetch friendlyName
const char *dlna_state(void);

typedef struct {
    bool playing;           // or about to (loading)
    bool active;            // playing or paused, not stopped
    bool next, seek;        // possible now
    uint32_t pos_ms, dur_ms;
} dlna_transport_t;
bool dlna_transport(dlna_transport_t *out);   // false: no track loaded
// AVTransport action ("Play", "Pause", "Next", "Previous", "Seek") as if a controller sent it.
esp_err_t dlna_control(const char *action, uint32_t seek_ms, char *err, size_t err_size);
// Title / artist / album of the current track from the controller's metadata ("" if none).
void dlna_track(char *title, char *artist, char *album, size_t n);   // UPnP TransportState, e.g. "PLAYING"
