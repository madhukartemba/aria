#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef enum {
    NET_JOIN_IDLE = 0,   // no network change requested since boot
    NET_JOIN_TRYING,     // net_set_wifi() in progress
    NET_JOIN_OK,         // joined; saved
    NET_JOIN_FAILED,     // gave up; back on the previous network, if there was one
} net_join_t;

typedef struct {
    char ssid[33];
    int rssi;
    bool secure;
} net_ap_t;

// Wi-Fi station + mDNS; reconnects on its own. Opens the "Aria-Setup-XXXX" access
// point when there is no network to join, or it cannot join for a while.
esp_err_t net_init(void);
bool net_is_connected(void);
int net_rssi(void);            // dBm, 0 when not connected
const char *net_ip(void);      // "" when not connected
const char *net_ssid(void);    // network Aria uses or is trying, "" if none
const char *net_hostname(void);   // <this>.local; follows the speaker's name
bool net_is_neighbour(uint32_t ip);   // another host on our Wi-Fi network; network byte order
const char *net_setup_ap(void);   // setup AP's SSID while it is open, else ""
void net_name_changed(void);   // re-announce under the new name and address (mDNS)

void net_share_antenna(bool with_bluetooth);   // Bluetooth needs Wi-Fi to pause now and then

// Try a new network; saved only once it works, otherwise Aria goes back to the old one.
esp_err_t net_set_wifi(const char *ssid, const char *password);
net_join_t net_join_state(int *reason);
esp_err_t net_scan(net_ap_t *out, int max, int *count);   // blocks ~2-3 s
