# The web app is embedded compressed.
set(INDEX_GZ "${CMAKE_CURRENT_BINARY_DIR}/index.html.gz")
set(ALL_GZ "${CMAKE_CURRENT_BINARY_DIR}/all.html.gz")

# The S31's board has lights and voltages that need these.
idf_build_get_property(target IDF_TARGET)
if(target STREQUAL "esp32s31")
    set(BOARD_REQUIRES bt esp_adc esp_driver_ledc)
else()                              # for the board with an ESP32 as radio; empty while Bluetooth is off
    set(BOARD_REQUIRES bt esp_driver_uart esp_driver_rmt)
endif()
if(CONFIG_ARIA_BOARD_MODULES)
    set(RADIO_IMG "${CMAKE_CURRENT_BINARY_DIR}/radio.img")
endif()

idf_component_register(
    SRCS "main.c" "audio.c" "tcp_stream.c" "live.c" "live_core.c" "net.c" "control.c" "leds.c" "display.c" "leds_rgb.c" "leds_pixels.c" "i2c_bus.c" "senses.c" "bluetooth.c" "bt_codec.c" "bt_send.c" "bt_radio.c" "radio_flash.c" "mic.c" "touch.c" "touch_row.c" "touch_gesture.c" "controls.c" "knob.c" "screen/screen.c" "screen/spectrum.c" "name.c" "captive.c" "usb_audio.c" "linein.c" "optical.c"
         "eq.c" "eq_dsp.c" "eq_biquad.S" "transport.c" "sleep.c" "sync.c" "sync_core.c" "group.c" "output_delay.c" "link_test.c" "link_codec.c" "stretch.c" "direct.c" "home.c" "home_core.c" "saved_groups.c" "update.c" "update_core.c"
         "airplay.c" "airplay_rtp.c" "dlna.c" "dlna_player.c"
    INCLUDE_DIRS "."
    LDFRAGMENTS "psram.lf"
    PRIV_REQUIRES esp_driver_i2s esp_mm esp_driver_gpio esp_driver_i2c esp_lcd esp_driver_touch_sens esp_driver_pcnt esp_wifi esp_netif esp_event esp_hw_support esp_hal_clock
                  nvs_flash esp_http_server app_update esp_app_format esp_timer lwip
                  mbedtls alac esp_http_client ${BOARD_REQUIRES}
    # AirPort Express RSA key (public knowledge, from shairport-sync); AirPlay 1
    # senders require receivers to prove they hold it.
    EMBED_FILES "airport_express.der"
    # Web app served by control.c; icons come from web/make_icons.py
                "${INDEX_GZ}" "${ALL_GZ}" ${RADIO_IMG} "sounds/chime.raw" "web/manifest.json" "web/touch.html" "web/icon.svg" "web/icon-180.png" "web/icon-512.png"
)

idf_build_get_property(python PYTHON)
foreach(page index all)
    string(TOUPPER "${page}_GZ" gz)
    add_custom_command(OUTPUT "${${gz}}"
        COMMAND ${python} -c "import gzip,sys; open(sys.argv[2],'wb').write(gzip.compress(open(sys.argv[1],'rb').read(), 9, mtime=0))"
                "${COMPONENT_DIR}/web/${page}.html" "${${gz}}"
        DEPENDS "${COMPONENT_DIR}/web/${page}.html" VERBATIM)
endforeach()

set_source_files_properties("link_codec.c" "stretch.c" PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")

# The optical output changes where the I2S driver has its buffers, see big_buffers() there.
idf_component_get_property(I2S_DIR esp_driver_i2s COMPONENT_DIR)
set_source_files_properties("optical.c" PROPERTIES INCLUDE_DIRECTORIES "${I2S_DIR}")

# The ESP32's program (../radio), built by the way and packed into ours: bt_radio.c gives it to the ESP32.
if(RADIO_IMG)
    set(RADIO "${COMPONENT_DIR}/../radio")
    add_custom_command(OUTPUT "${RADIO_IMG}"
        COMMAND ${CMAKE_COMMAND} -E env --unset=IDF_TARGET --unset=SDKCONFIG --unset=SDKCONFIG_DEFAULTS
                ${python} "$ENV{IDF_PATH}/tools/idf.py" -C "${RADIO}" -B "${CMAKE_BINARY_DIR}/radio" -D "SDKCONFIG=${CMAKE_BINARY_DIR}/radio/sdkconfig" -D IDF_TARGET=esp32 build
        COMMAND ${python} "${RADIO}/pack.py" "${CMAKE_BINARY_DIR}/radio" "${RADIO_IMG}"
        DEPENDS "${RADIO}/main/radio.c" "${RADIO}/main/radio_proto.h" "${RADIO}/main/CMakeLists.txt" "${RADIO}/sdkconfig.defaults" "${RADIO}/pack.py"
        COMMENT "Program of the ESP32 beside the S3" VERBATIM USES_TERMINAL)
endif()
