#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// AirPlay 2 receiver that also accepts classic AirPlay 1 senders (components/airplay2).
// Call after net_init() (needs mDNS).
esp_err_t airplay_start(void);
void airplay_name_changed(void);    // re-advertise under name_get()

// The sending device while a session is open, else "": address and own name.
void airplay_client(char *ip, size_t ip_size, char *name, size_t name_size);
int airplay_version(void);          // protocol of the session: 1, 2, or 0 = none
// Current track as told by the sender ("" / 0 if it does not say).
void airplay_track(char *title, char *artist, char *album, size_t n);
void airplay_position(uint32_t *pos_ms, uint32_t *dur_ms);

// Remote control of the current sender. Commands: playpause, nextitem, previtem.
bool airplay_has_remote(void);
esp_err_t airplay_remote(const char *cmd, char *err, size_t err_size);
