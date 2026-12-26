#pragma once

// Equalizer settings: text format, storage (NVS audio/eq) and hand-over to the audio
// task. The filters themselves are in eq_dsp.c.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

void eq_init(uint32_t rate);
bool eq_enabled(void);

// Replace the settings with an Equalizer APO / REW / AutoEq style text:
//   EQ: ON                                            (optional, default ON)
//   Preamp: auto                                      (or -6.2 dB; default auto)
//   Filter 1: ON PK Fc 105 Hz Gain -3.5 dB Q 1.41     (PK LS HS LP HP NO; up to 10)
// Other lines are ignored. On failure nothing changes and err says why. Saved 2 s later.
esp_err_t eq_set_text(const char *text, char *err, size_t err_size);
void eq_json(char *out, size_t size);   // needs ~1.3 KB

// Called by the audio core.
void eq_set_rate(uint32_t rate);
// `which`: 0 = what plays, 1 = the line-in mixed into it; same settings, each with its own past.
int eq_process(int which, int32_t *pcm, int frames);   // see eq_run()
void eq_idle(int which);                               // no audio for a while: forget the past
void eq_count_clipped(uint32_t samples);
