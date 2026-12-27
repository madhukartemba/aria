#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// Plays what this speaker plays on other Arias too, in time (docs/sync.md). The members are
// kept in NVS by their fixed ID, so they are found again under a new IP address.

#define GROUP_MAX CONFIG_ARIA_GROUP_MAX   // besides this speaker
#define GROUP_JSON_SIZE (96 + 196 * GROUP_MAX)

esp_err_t group_start(void);
// `list`: the members' IP addresses, separated by spaces, commas or line breaks; empty ends
// the group. On an error `err` says why, for people, and nothing changes.
esp_err_t group_set(const char *list, char *err, size_t err_size);
int group_count(void);
// Line-in straight to the others instead of over the router, if all of them hear it (docs/link.md). Kept in NVS.
bool group_low_delay(void);
esp_err_t group_set_low_delay(bool on);
// {"id":"...","max":4,"low":the setting,"direct":it is in use,
//  "members":[{"address","id","state","error_us","buffered_ms","recovered","lost","direct":it hears us}]}
void group_json(char *out, size_t n);
