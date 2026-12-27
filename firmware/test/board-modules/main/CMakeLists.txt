set(ARIA "../../../main")
idf_component_register(SRCS "board_modules_test.c" "${ARIA}/screen/screen.c" "${ARIA}/screen/spectrum.c" "${ARIA}/radio_flash.c" "${ARIA}/touch_gesture.c"
                       INCLUDE_DIRS "." "../../board/main" "${ARIA}" "${ARIA}/screen"
                       PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_driver_i2c esp_driver_uart esp_driver_usb_serial_jtag
                                     esp_lcd esp_wifi esp_netif esp_event nvs_flash esp_timer esp_psram spi_flash app_update)
