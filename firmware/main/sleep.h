#pragma once

// Sleep timer: the music fades out and is then paused.

#define SLEEP_MAX_MIN 600

// Also starts a running timer afresh; 0 turns it off.
void sleep_set(int minutes);
void sleep_set_s(int seconds);
int sleep_left_s(void);   // 0 = off
