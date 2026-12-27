#pragma once

// Programs an ESP32 through the loader in its ROM (Espressif's serial protocol, as esptool speaks it), as plain C without
// hardware: bt_radio.c feeds it, test/radio_test.c runs it against a made-up ESP32.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    void (*write)(const uint8_t *data, size_t len);
    int (*read)(uint8_t *data, size_t len, uint32_t ms);   // up to len bytes; 0 after ms without any
} radio_port_t;

// What radio/pack.py makes: everything from 0x1000 on, packed with zlib
typedef struct {
    uint32_t size, packed;     // bytes
    char md5[32];              // of the unpacked ones, in hex as the ROM says it
    uint8_t data[];
} radio_image_t;

typedef enum {
    RADIO_FLASHED,
    RADIO_WAS_THERE,           // the same program: writing it again would not help
    RADIO_NO_LOADER,           // no answer: GPIO 0 not wired, or something else holds RX0
    RADIO_FLASH_FAILED,
} radio_flash_t;

// The ESP32 has just been started with GPIO 0 low, at 115200 baud. Takes half a minute; `step` hears the per cent.
radio_flash_t radio_flash(const radio_port_t *port, const radio_image_t *image, void (*step)(int percent));

// For the board test, which tries every wire between the two chips this way: test/board-modules
bool radio_sync(const radio_port_t *port);              // is the loader there?
bool radio_write_reg(const radio_port_t *port, uint32_t address, uint32_t value);
bool radio_read_reg(const radio_port_t *port, uint32_t address, uint32_t *value);
