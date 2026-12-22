idf_component_register(
    SRCS "main.c" "audio.c" "tcp_stream.c" "net.c" "control.c" "leds.c" "name.c" "captive.c" "usb_audio.c"
         "eq.c" "eq_dsp.c" "transport.c"
         "airplay.c" "airplay_rtp.c" "dlna.c" "dlna_player.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_wifi esp_netif esp_event esp_hw_support
                  nvs_flash esp_http_server app_update esp_app_format esp_timer lwip
                  mbedtls alac esp_http_client
    # AirPort Express RSA key (public knowledge, from shairport-sync); AirPlay 1
    # senders require receivers to prove they hold it.
    EMBED_FILES "airport_express.der"
    # Web app served by control.c; icons come from web/make_icons.py
                "web/index.html" "sounds/chime.raw" "web/manifest.json" "web/icon.svg" "web/icon-180.png" "web/icon-512.png"
)
