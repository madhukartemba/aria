#pragma once

#include "touch_gesture.h"
#include "transport.h"

// What fingers on the speaker do (touch points and knob): it happens, and the display shows it. These never wait; a task
// carries out what takes long, since a sender may need seconds to answer.
void controls_volume(int by);
void controls_act(transport_cmd_t cmd);      // play/pause, next or previous
void controls_gesture(gesture_t g, float mm);  // mm with GESTURE_SLIDE: one step of the volume each
void controls_pair(void);                    // a phone can be paired over Bluetooth
