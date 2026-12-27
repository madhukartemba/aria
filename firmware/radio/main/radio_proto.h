#pragma once

// Shared by the ESP32's program (radio/main/radio.c) and the S3's (main/bt_radio.c).
// Count up when the ESP32's program changes: the S3 then gives it the new one.
#define RADIO_VERSION   1

#define RADIO_STR_(x)   #x
#define RADIO_STR(x)    RADIO_STR_(x)
#define RADIO_HELLO_ANY "aria-radio "
#define RADIO_HELLO     RADIO_HELLO_ANY RADIO_STR(RADIO_VERSION)
#define RADIO_SAY_BAUD  115200
#define RADIO_HCI_BAUD  921600
