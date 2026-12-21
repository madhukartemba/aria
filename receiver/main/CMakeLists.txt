idf_component_register(
    SRCS "main.c" "audio.c" "stream_rx.c" "net.c" "control.c" "leds.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_wifi esp_netif esp_event
                  nvs_flash esp_http_server app_update esp_app_format esp_timer lwip
)
