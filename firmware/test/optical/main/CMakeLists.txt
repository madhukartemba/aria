idf_component_register(SRCS optical_test.c
                       PRIV_REQUIRES esp_driver_i2s esp_driver_rmt esp_driver_gpio app_update esp_timer
                       EMBED_FILES ../../../main/sounds/chime.raw)
