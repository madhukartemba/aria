#pragma once

#include "esp_err.h"

// HTTP on port 80: / (page), /status, /volume?level=N, /tone?freq=&ms=, POST /ota
esp_err_t control_start(void);

// Has the web server's task do something, and waits for it: its stack is in internal RAM, as whatever touches the flash memory needs.
// Not from that task itself, and not with a lock that a request may wait for.
esp_err_t control_run(void (*what)(void *), void *arg);
