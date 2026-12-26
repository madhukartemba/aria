# The web app is embedded compressed.
set(INDEX_GZ "${CMAKE_CURRENT_BINARY_DIR}/index.html.gz")

# Only the S31 has Classic Bluetooth, and its board the lights and voltages that need these.
idf_build_get_property(target IDF_TARGET)
if(target STREQUAL "esp32s31")
    set(S31_REQUIRES bt esp_adc esp_driver_ledc)
endif()

idf_component_register(
    SRCS "main.c" "audio.c" "tcp_stream.c" "live.c" "live_core.c" "net.c" "control.c" "leds.c" "display.c" "leds_rgb.c" "i2c_bus.c" "senses.c" "bluetooth.c" "bt_codec.c" "bt_send.c" "mic.c" "touch.c" "touch_gesture.c" "controls.c" "knob.c" "screen/screen.c" "screen/spectrum.c" "name.c" "captive.c" "usb_audio.c" "linein.c" "optical.c"
         "eq.c" "eq_dsp.c" "transport.c" "sleep.c" "sync.c" "sync_core.c" "group.c"
         "airplay.c" "airplay_rtp.c" "dlna.c" "dlna_player.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_i2s esp_driver_gpio esp_driver_i2c esp_lcd esp_driver_touch_sens esp_driver_pcnt esp_wifi esp_netif esp_event esp_hw_support esp_hal_clock
                  nvs_flash esp_http_server app_update esp_app_format esp_timer lwip
                  mbedtls alac esp_http_client ${S31_REQUIRES}
    # AirPort Express RSA key (public knowledge, from shairport-sync); AirPlay 1
    # senders require receivers to prove they hold it.
    EMBED_FILES "airport_express.der"
    # Web app served by control.c; icons come from web/make_icons.py
                "${INDEX_GZ}" "sounds/chime.raw" "web/manifest.json" "web/touch.html" "web/icon.svg" "web/icon-180.png" "web/icon-512.png"
)

idf_build_get_property(python PYTHON)
add_custom_command(OUTPUT "${INDEX_GZ}"
    COMMAND ${python} -c "import gzip,sys; open(sys.argv[2],'wb').write(gzip.compress(open(sys.argv[1],'rb').read(), 9, mtime=0))"
            "${COMPONENT_DIR}/web/index.html" "${INDEX_GZ}"
    DEPENDS "${COMPONENT_DIR}/web/index.html" VERBATIM)
