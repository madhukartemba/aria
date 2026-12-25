#pragma once

#include <stddef.h>
#include "esp_err.h"

// The speaker's name, as AirPlay, DLNA and mDNS show it. Stored in NVS so a rename
// from the control page survives reboots; CONFIG_ARIA_DEVICE_NAME until then.
#define NAME_MAX_LEN 48   // bytes (UTF-8); the AirPlay mDNS instance adds 13 more

void name_init(void);                    // load from NVS; call after nvs_flash_init
void name_get(char *out, size_t n);
// Validates (1..NAME_MAX_LEN bytes after trimming, no control characters), saves,
// and re-announces under the new name. ESP_ERR_INVALID_ARG if the name is unusable.
esp_err_t name_set(const char *name);
// Fixed ID of this speaker: 12 hex digits (its MAC address), unlike name and IP address.
const char *name_id(void);
