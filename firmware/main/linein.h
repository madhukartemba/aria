#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Line-in: a PCM1808 ADC on the DAC's I2S clocks. It plays by itself when there is sound on it,
// and lets go after a while of silence. Off until it is turned on: without an ADC the open data
// pin picks up all sorts of things.
esp_err_t linein_start(void);
bool linein_enabled(void);
esp_err_t linein_set_enabled(bool on);   // at once, and remembered
// Always mixed: added to whatever plays instead of taking over the speaker, and never interrupted.
// A group hears it, too, and then it is as late as everything else there.
bool linein_mix(void);
esp_err_t linein_set_mix(bool on);
const char *linein_state(void);          // "off", "waiting", "playing"
float linein_delay_ms(void);             // from the input to the output while it plays, without the converters' filters (1 ms)
float linein_level(void);                // dBFS of the last moment, without hum below 20 Hz; -120 = none
