// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// AirPlay 2: messages from us to the sender, over the session's event connection.

#include <stdbool.h>
#include "rtsp_conn.h"

// MediaRemote command numbers.
enum { EVENT_CMD_TOGGLE_PLAY_PAUSE = 2, EVENT_CMD_NEXT = 4, EVENT_CMD_PREVIOUS = 5 };

void event_channel_init(void);
// Called by the session: SETUP (after pairing), then the event task.
void event_channel_prepare(const rtsp_conn_t *conn);
void event_channel_connected(int sock);
bool event_channel_receive(int sock);          // something arrived; false = broken
void event_channel_closed(void);

bool event_channel_open(void);                 // a session with an event connection
// Both wait for the sender's answer (up to 2 s); return its RTSP status, 0 = none.
int event_channel_media_command(int command);
int event_channel_volume(double volume);       // 0..1, moves the sender's slider
