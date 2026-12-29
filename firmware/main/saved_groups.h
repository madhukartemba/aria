#pragma once
// Speakers that are often used together, under a name. Every speaker keeps the same list; whoever changes it (the
// page for all speakers, the phone app) writes it to all of them and brings those up to date that were away.
//
//   rev 7
//   Upstairs<tab>0123456789AB 0123456789AC
//
// Of two lists the one with the higher number counts, with the same number the one that strcmp() finds greater.

#include <stddef.h>
#include "esp_err.h"

#define SAVED_GROUPS_SIZE 2048   // of the text, with its 0

esp_err_t saved_groups_init(void);
void saved_groups_get(char *out, size_t n);
// ESP_ERR_INVALID_ARG: not such a list; ESP_ERR_INVALID_VERSION: ours counts
esp_err_t saved_groups_set(const char *text);
