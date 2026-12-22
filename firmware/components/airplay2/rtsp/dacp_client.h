// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The sender's remote-control service (DACP); the application talks to it.

#include <stdbool.h>
#include <stdint.h>

void dacp_set_session(const char *dacp_id, const char *active_remote, uint32_t client_ip);
void dacp_clear_session(void);
bool dacp_probe_service(void);
