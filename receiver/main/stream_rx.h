#pragma once

#include "esp_err.h"

// TCP server on CONFIG_WA_STREAM_PORT. A client sends raw s16le stereo PCM;
// a new client replaces the current one.
esp_err_t stream_rx_start(void);
const char *stream_rx_client(void);   // peer "ip:port", "" when none
