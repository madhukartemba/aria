#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// Plays what this speaker plays on other Arias too, in time (docs/sync.md). The members are
// kept in NVS by their fixed ID, so they are found again under a new IP address.

#define GROUP_MAX CONFIG_ARIA_GROUP_MAX   // besides this speaker
#define GROUP_JSON_SIZE (64 + 176 * GROUP_MAX)

esp_err_t group_start(void);
// `list`: the members' IP addresses, separated by spaces, commas or line breaks; empty ends
// the group. On an error `err` says why, for people, and nothing changes.
esp_err_t group_set(const char *list, char *err, size_t err_size);
int group_count(void);
// {"id":"...","max":4,"members":[{"address","id","state","error_us","buffered_ms","recovered","lost"}]}
void group_json(char *out, size_t n);
