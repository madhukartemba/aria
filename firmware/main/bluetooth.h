#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "sdkconfig.h"

// Bluetooth for music (A2DP, AAC and SBC): on the ESP32-S31, and on an S3 with an ESP32 as its radio (bt_radio.c), since the
// S3 has no Classic Bluetooth. One direction at a time:
// Aria plays what a phone or computer sends, or sends what it plays to headphones or another speaker (bt_send.c). Off by
// default (NVS `device`/`bluetooth`). Only a phone that was let in while pairing was open, or headphones that were chosen in
// the app, can connect.
#if CONFIG_ARIA_BLUETOOTH

esp_err_t bluetooth_start(void);              // after net_init(), before control_start()
bool bluetooth_there(void);                   // false: this board has no radio for it
bool bluetooth_enabled(void);
esp_err_t bluetooth_set_enabled(bool on);     // saved; with nothing paired yet it opens pairing as well
esp_err_t bluetooth_pair(bool open);          // visible to new phones for three minutes; turns Bluetooth on and round if needed
bool bluetooth_pairing(void);
void bluetooth_forget(void);                  // all paired phones and headphones
void bluetooth_name_changed(void);
void bluetooth_wake(void);                    // its task has something to do

// Sending
bool bluetooth_sends(void);                   // the direction that is chosen
esp_err_t bluetooth_set_sends(bool send);     // saved
typedef struct {
    uint8_t addr[6];
    char name[55];
    uint8_t volume;      // that it had last; 0 = never had one
    bool saved, connected;
} bluetooth_sink_t;
int bluetooth_sinks(bluetooth_sink_t *out, int max);      // remembered ones first, then those the last search found
// The first two turn Bluetooth on and to sending if needed, the last one back to receiving
esp_err_t bluetooth_search(void);                         // for ten seconds
esp_err_t bluetooth_connect(const uint8_t *addr);
esp_err_t bluetooth_disconnect(void);
bool bluetooth_plays_here(void);                          // on this speaker as well, while headphones are connected
esp_err_t bluetooth_set_plays_here(bool on);

void bluetooth_device(char *out, size_t size);                                // name of the connected phone or headphones, "" if none
void bluetooth_track(char *title, char *artist, char *album, size_t size);    // size of each

bool bluetooth_has_remote(uint32_t *pos_ms, uint32_t *dur_ms);
typedef enum { BLUETOOTH_PLAY, BLUETOOTH_PAUSE, BLUETOOTH_NEXT, BLUETOOTH_PREV } bluetooth_key_t;
bool bluetooth_key(bluetooth_key_t key);

int bluetooth_json(char *out, size_t size);   // a member for /status with a comma behind it, without the phone's name

#endif
