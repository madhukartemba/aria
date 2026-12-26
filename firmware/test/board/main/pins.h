// What hangs on the pins of the ESP32-S31 on the board (hardware/s31). check_pins.py compares it with design.py.
#pragma once

#include <stdint.h>

typedef enum {
    PIN_PLAIN,       // nothing on the board says whether it is soldered
    PIN_PULLED_UP,   // 4.7 or 10 kohm to 3.3 V
    PIN_PULLED_DOWN, // 47 kohm to ground
    PIN_LED,         // light and 470 ohm to 3.3 V
    PIN_LISTEN,      // a chip's output is on it: do not drive it
} pin_kind_t;

typedef struct {
    uint8_t gpio, pad;       // pad: of the module
    pin_kind_t kind;
    const char *net;         // as in design.py
} board_pin_t;

// Left out: 33, 34, 58, 59 (the ways to talk to this program), 36, 60 (must stay open), free pins.
static const board_pin_t PINS[] = {
    {2, 4, PIN_LED, "LIGHT4_B"},         {3, 5, PIN_LED, "LIGHT4_G"},          {4, 6, PIN_LED, "LIGHT4_R"},
    {0, 8, PIN_PLAIN, "OPTICAL"},        {6, 10, PIN_LISTEN, "OUT_DETECT"},    {7, 11, PIN_PULLED_DOWN, "XSMT"},
    {35, 12, PIN_PLAIN, "LINE_DETECT"},  {20, 15, PIN_PULLED_UP, "KNOB_PUSH"}, {21, 16, PIN_PULLED_UP, "KNOB_B"},
    {22, 17, PIN_PULLED_UP, "KNOB_A"},   {23, 18, PIN_LISTEN, "MIC_DATA"},     {24, 19, PIN_PLAIN, "MIC_CLK_MCU"},
    {25, 20, PIN_LISTEN, "ADC_OUT"},     {37, 22, PIN_PLAIN, "BCK_MCU"},       {38, 23, PIN_PLAIN, "LRCK_MCU"},
    {39, 24, PIN_PLAIN, "DIN_MCU"},      {40, 25, PIN_PLAIN, "MCLK_MCU"},      {61, 27, PIN_PULLED_UP, "BOOT"},
    {42, 28, PIN_LED, "LIGHT1_B"},       {43, 29, PIN_PLAIN, "CC1_SENSE"},     {44, 30, PIN_LED, "LIGHT1_G"},
    {45, 31, PIN_PLAIN, "CC2_SENSE"},    {46, 32, PIN_LED, "LIGHT1_R"},        {47, 33, PIN_PLAIN, "5V_SENSE"},
    {54, 34, PIN_LED, "LIGHT2_G"},       {55, 35, PIN_LED, "LIGHT3_B"},        {56, 38, PIN_PULLED_UP, "SCL"},
    {57, 39, PIN_PULLED_UP, "SDA"},      {8, 42, PIN_PLAIN, "TOUCH3_MCU"},     {9, 43, PIN_PLAIN, "TOUCH6_MCU"},
    {10, 44, PIN_PLAIN, "TOUCH4_MCU"},   {11, 45, PIN_PLAIN, "TOUCH5_MCU"},    {12, 46, PIN_PLAIN, "TOUCH1_MCU"},
    {13, 47, PIN_PLAIN, "TOUCH2_MCU"},   {50, 58, PIN_LED, "LIGHT2_B"},        {51, 59, PIN_LED, "LIGHT2_R"},
    {52, 60, PIN_LED, "LIGHT3_G"},       {53, 61, PIN_LED, "LIGHT3_R"},
};
#define PIN_COUNT ((int)(sizeof(PINS) / sizeof(PINS[0])))
