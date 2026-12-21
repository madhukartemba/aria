#pragma once

#include "esp_err.h"

// HTTP on port 80: / (page), /status, /volume?level=N, /tone?freq=&ms=, POST /ota
esp_err_t control_start(void);
