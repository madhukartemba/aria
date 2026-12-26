#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"

// The bus that display and light sensor share. Opened at the first call; SDA and SCL are found either way round.
// NULL if nothing answers on it.
i2c_master_bus_handle_t i2c_bus_get(void);
bool i2c_bus_has(uint8_t address);
