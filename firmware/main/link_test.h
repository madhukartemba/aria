#pragma once

#include "esp_http_server.h"

// Development: how reliably and how soon do packets get from one Aria to another, directly (ESP-NOW)
// or through the router (UDP)? tools/link_test.py runs it. Adds /api/link to the web server.
void link_test_register(httpd_handle_t server);
