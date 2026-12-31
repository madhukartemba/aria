#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_a2dp_api.h"
#include "esp_avrc_api.h"
#include "esp_err.h"
#include "esp_gap_bt_api.h"

// The other direction of bluetooth.c: Aria as the "phone" of headphones or a Bluetooth speaker. They get what the DAC gets,
// after equalizer and volume. bluetooth.c brings the stack up and down and passes the events on; everybody else but audio.c
// uses bluetooth.h.
void bt_send_init(void);              // once: reads the remembered headphones
esp_err_t bt_send_up(void);           // the profile, when the rest of the stack is up
void bt_send_down(void);
void bt_send_radio_lost(void);        // before that: the connection is gone, and the stack does not know
void bt_send_tick(void);              // every 300 ms and after each event, from the Bluetooth task

void bt_send_gap(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *p);
void bt_send_a2dp(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *p);
void bt_send_button(int code);        // on the headphones
void bt_send_has_volume(bool yes);    // they have a volume that can be set from here (AVRCP's absolute volume)
void bt_send_volume_set(void);        // they have taken it over
void bt_send_volume(int volume);      // somebody has changed it there, 0..127

void bt_send_search(void);            // both also before bt_send_up()
void bt_send_connect(const uint8_t *addr);

bool bt_send_remembers(const uint8_t *addr);
void bt_send_forget(void);
bool bt_send_connectable(void);       // headphones call by themselves when they are switched on
const char *bt_send_state(void);
bool bt_send_connected(void);
int bt_send_delay_ms(void);
uint32_t bt_send_gaps(void);

// For audio.c: s32 stereo. Never waits.
void bt_send_write(const int32_t *pcm, uint32_t frames, uint32_t rate);
