#pragma once

#include <stdbool.h>
#include "esp_err.h"

// 0.91" OLED (SSD1306, 128x32) on I2C. Returns an error if none answers; the speaker works without it.
esp_err_t display_start(void);
bool display_present(void);
// 1..100; saved 2 s after the last change. The screen lights up to show it.
int display_get_brightness(void);
void display_set_brightness(int percent);
// For a display that is mounted upside down. Saved at once: not from a task with its stack in PSRAM.
bool display_turned(void);
esp_err_t display_set_turned(bool turned);

// Answers to a touch. All of them light the screen; without a display they do nothing.
typedef enum { DISPLAY_PLAY = 1, DISPLAY_PAUSE, DISPLAY_NEXT, DISPLAY_PREVIOUS, DISPLAY_UNAVAILABLE } display_action_t;
void display_show_action(display_action_t action);
void display_show_volume(void);
void display_wake(void);
