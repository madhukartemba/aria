idf_component_register(
    SRCS "port.c" "rtsp/event_channel.c"
         "audio/alac_magic_cookie.c" "audio/audio_buffer.c" "audio/audio_clock_map.c" "audio/audio_crypto.c"
         "audio/audio_decode_worker.c" "audio/audio_decoder.c" "audio/audio_engine_v2.c" "audio/audio_epoch.c"
         "audio/audio_receiver.c" "audio/audio_scheduler.c" "audio/audio_stream.c"
         "audio/audio_stream_buffered.c" "audio/audio_stream_realtime.c" "audio/audio_timeline.c"
         "audio/audio_timing.c" "audio/rtp_resend.c"
         "clock/mdns_airplay.c" "clock/ntp_clock.c" "clock/ptp_clock.c" "clock/socket_utils.c"
         "hap/hap.c" "hap/hap_crypto.c" "hap/hap_pair_setup.c" "hap/hap_pair_verify.c" "hap/srp.c" "hap/tlv8.c"
         "plist/base64.c" "plist/bplist_builder.c" "plist/bplist_parser.c" "plist/plist_xml.c"
         "rtsp/rtsp_conn.c" "rtsp/rtsp_crypto.c" "rtsp/rtsp_fairplay.c" "rtsp/rtsp_handlers.c"
         "rtsp/rtsp_message.c" "rtsp/rtsp_rsa.c" "rtsp/rtsp_server.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "audio" "clock" "hap" "plist" "rtsp"
    PRIV_REQUIRES esp_timer esp_netif esp_wifi esp_app_format esp_hw_support lwip mbedtls nvs_flash)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-maybe-uninitialized -Wno-missing-field-initializers)
