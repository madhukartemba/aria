#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// USB audio: the native USB port (marked "PROG") acts as a USB speaker (UAC2,
// 44.1 or 48 kHz, 24-bit stereo) for a computer, phone or console. While it is on, that port
// no longer offers the USB serial/JTAG used for flashing; use OTA or the "UART" port.
esp_err_t usb_audio_start(void);   // does nothing if turned off in settings
bool usb_audio_enabled(void);      // setting (takes effect after a restart)
esp_err_t usb_audio_set_enabled(bool on);
const char *usb_audio_state(void); // "off", "unplugged", "connected", "playing"
// Media keys for the computer (it decides which app gets them).
typedef enum { USB_KEY_PLAYPAUSE, USB_KEY_NEXT, USB_KEY_PREV } usb_key_t;
bool usb_audio_has_keys(void);
bool usb_audio_key(usb_key_t key);
const char *usb_audio_host(void);  // guessed host OS: "macos", "other", "unknown"; "" unplugged
uint32_t usb_audio_lost(void);     // frames that were taken from the driver too late, since the start
