#pragma once

#include "esp_err.h"

// TCP server on CONFIG_ARIA_STREAM_PORT. A client sends raw s16le stereo PCM;
// a new client replaces the current one.
esp_err_t tcp_stream_start(void);
const char *tcp_stream_client(void);   // peer "ip:port", "" when none
