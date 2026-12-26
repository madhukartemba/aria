#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

// What the board notices of its surroundings: how bright the room is (VEML7700, any board that has one), and on the
// S31 board also what is plugged in and what the USB-C source offers.
esp_err_t senses_start(void);            // after display_start()

bool senses_has_light(void);
// Brightness of display and lights in percent: what fits the light in the room, or `fixed` without a sensor or with
// the automatic turned off.
int senses_brightness(int fixed);
bool senses_learn_brightness(int percent);       // the owner wants this now: remember it for this light. False: not automatic
void senses_forget_brightness(void);             // what has been learned
bool senses_auto_brightness(void);
esp_err_t senses_set_auto_brightness(bool on);   // saved; on by default

bool senses_line_in_empty(void);         // certainly no plug in it
bool senses_supply_low(void);            // the 5 V sag, the USB port or its cable is too weak

int senses_json(char *out, size_t size); // members for /status, each with a comma behind it
