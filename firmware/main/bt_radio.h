#pragma once

#include <stdbool.h>
#include "esp_err.h"

// What is below the Bluetooth stack: the S31's own radio, or on hardware/s3-modules an ESP32 beside the S3, which gets its
// program (radio/) from here. Only bluetooth.c uses this, all from its own task except bt_radio_there() and bt_radio_note().
bool bt_radio_there(void);            // false: a board without it
void bt_radio_prepare(void);          // once after the start: a radio that needs a new program gets it now. May take a minute
esp_err_t bt_radio_up(void);          // before the stack
void bt_radio_down(void);             // after it
bool bt_radio_lost(void);             // it has stopped by itself. The stack has to go down and up again
void bt_radio_revive(void);           // ...and this before: the stack waits for answers when it goes down
void bt_radio_avoid_wifi(void);       // while the stack is up, now and then
const char *bt_radio_note(void);      // for people: what it is doing or why it does not work, "" if there is nothing to say
