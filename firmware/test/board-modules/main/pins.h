// What hangs on the pins of the S3-PRO on hardware/s3-modules. check_pins.py compares it with design.py.
#pragma once

#include <stdint.h>

typedef enum {
    PIN_PLAIN,       // nothing on the board says whether it is soldered
    PIN_PULLED_UP,   // by the modules for display and light sensor
    PIN_PULLED_DOWN,
    PIN_LISTEN,      // another chip's output may be on it: do not drive it
} pin_kind_t;

typedef struct {
    uint8_t gpio;
    pin_kind_t kind;
    const char *net;         // as in design.py
    const char *to;          // where it goes, for people
} board_pin_t;

#define LIGHTS_TO_GROUND     // both lights hang between their pin and ground

static const board_pin_t PINS[] = {
    {1, PIN_LISTEN, "TOUCH1", "touch plug T1"},          {2, PIN_LISTEN, "TOUCH2", "touch plug T2"},
    {7, PIN_LISTEN, "TOUCH3", "touch plug T3"},          {8, PIN_LISTEN, "TOUCH4", "touch plug T4"},
    {15, PIN_PULLED_UP, "SDA", "SDA of display and light sensor"}, {16, PIN_PULLED_UP, "SCL", "SCL of display and light sensor"},
    {4, PIN_PLAIN, "BCK", "BCK of both sound modules"},  {5, PIN_PLAIN, "LRCK", "LCK and LRC of the sound modules"},
    {6, PIN_PLAIN, "DAC_DIN", "PCM5102 DIN"},            {48, PIN_PLAIN, "XSMT", "PCM5102 XSMT"},
    {18, PIN_PLAIN, "MCLK", "PCM1808 SCK"},              {39, PIN_LISTEN, "ADC_OUT", "PCM1808 OUT"},
    {17, PIN_PLAIN, "OPTICAL", "red LED"},               {41, PIN_PLAIN, "LIGHT_ON", "white LED"},
    {13, PIN_PLAIN, "BT_TX_DATA", "ESP32 D22"},          {21, PIN_PLAIN, "BT_BCK", "ESP32 D26"},
    {9, PIN_PLAIN, "BT_UART_TX", "ESP32 RX2"},           {12, PIN_PLAIN, "BT_IO0", "ESP32 GPIO 0, the wire to IO0"},
    {47, PIN_LISTEN, "BT_RX_DATA", "ESP32 D23"},         {38, PIN_LISTEN, "BT_WS", "ESP32 D25"},
    {10, PIN_LISTEN, "BT_UART_RX", "ESP32 TX2"},         {3, PIN_LISTEN, "BT_BOOT_RX", "ESP32 TX0"},
    {14, PIN_LISTEN, "BT_BOOT_TX", "ESP32 RX0"},         {11, PIN_LISTEN, "BT_EN", "ESP32 EN"},
};
#define PIN_COUNT ((int)(sizeof(PINS) / sizeof(PINS[0])))
