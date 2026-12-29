#pragma once

#include <stddef.h>
#include "esp_err.h"

// Sound with a low delay from a phone, over UDP on CONFIG_ARIA_LIVE_PORT: small packets, a buffer as small as
// the Wi-Fi allows (live_core.c), and the shortest way to the DAC. Where the stream on TCP is half a second
// late, this is a few tens of milliseconds, but a Wi-Fi that hangs is heard. Not for a group.

esp_err_t live_start(void);
void live_json(char *out, size_t len);   // for /status
float live_delay_ms(void);               // 0 = it does not play
