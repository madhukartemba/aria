#pragma once
// Packets straight from this speaker to all others in reach, without the router: nobody confirms them,
// so some are lost (docs/link.md). For the low delay of a group (group.c, sync.c).

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define DIRECT_MAX 1426     // bytes in one packet

// Calls `fn` from the Wi-Fi task for every packet that arrives. It must be quick. Two of them at most: the
// leader's and the follower's.
esp_err_t direct_listen(void (*fn)(const uint8_t *data, int len));

// Before the first packet, and again after Wi-Fi has been away.
esp_err_t direct_prepare(void);
// From any task
bool direct_send(const uint8_t *data, int len);
