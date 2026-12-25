idf_component_register(SRCS "linein_test.c"
                       PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_wifi esp_netif esp_event nvs_flash
                                     esp_http_server app_update esp_timer esp_psram)
