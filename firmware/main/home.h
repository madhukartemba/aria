#pragma once
// One address and one website for all speakers of a home: http://aria.local (CONFIG_ARIA_HOSTNAME). One of them
// answers to it; when it is gone another does so within a quarter of a minute (home_core.h). Also the list of the
// speakers for the website.

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "home_core.h"

#define HOME_JSON_SIZE (32 + (HOME_MAX + 1) * 180)

esp_err_t home_start(void);          // needs name_init() and net_init()
// Is this the host name that all speakers share ("aria.local", with or without a port)?
bool home_is_shared_host(const char *host);
// [{"id","name","address"}], this one first
void home_json(char *out, size_t n);
// Of the others, as lwIP has them; returns how many
int home_addresses(uint32_t *ip, int max);
