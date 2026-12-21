#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t net_init(void);    // Wi-Fi station + mDNS; reconnects on its own
bool net_is_connected(void);
int net_rssi(void);          // dBm, 0 when not connected
const char *net_ip(void);    // "" when not connected
