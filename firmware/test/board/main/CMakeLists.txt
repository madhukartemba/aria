set(ARIA "../../../main")
idf_component_register(SRCS "board_test.c" "${ARIA}/screen/screen.c" "${ARIA}/screen/spectrum.c"
                       INCLUDE_DIRS "." "${ARIA}" "${ARIA}/screen"
                       PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_driver_i2c esp_driver_uart esp_driver_usb_serial_jtag
                                     esp_driver_touch_sens esp_adc esp_lcd esp_wifi esp_netif esp_event nvs_flash
                                     esp_timer esp_psram spi_flash app_update)
