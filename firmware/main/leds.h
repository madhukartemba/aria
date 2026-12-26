#pragma once

#include <stdbool.h>

void leds_init(void);            // all dark; first thing after the start
void leds_start(void);           // when everything else runs: from now on the lights follow it
void leds_set_wifi(bool on);
void leds_set_playing(bool on);
