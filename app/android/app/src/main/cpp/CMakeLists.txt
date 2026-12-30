# This phone as a speaker of a group: the firmware's own follower (sync.c) with Android's sound
# output under it. The headers that sync.c wants from ESP-IDF all lead to port.h.
cmake_minimum_required(VERSION 3.22)
project(aria_speaker C)

set(FIRMWARE ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../firmware/main)
set(PORT ${CMAKE_CURRENT_BINARY_DIR}/port)
foreach(h esp_err.h esp_heap_caps.h esp_log.h esp_timer.h freertos/FreeRTOS.h freertos/idf_additions.h
          freertos/semphr.h freertos/task.h lwip/sockets.h sdkconfig.h)
    file(WRITE ${PORT}/${h} "#pragma once\n#include \"port.h\"\n")
endforeach()

add_library(aria_speaker SHARED phone_speaker.c ${FIRMWARE}/sync.c ${FIRMWARE}/sync_core.c
            ${FIRMWARE}/stretch.c ${FIRMWARE}/link_codec.c)
target_include_directories(aria_speaker PRIVATE ${PORT} ${CMAKE_CURRENT_SOURCE_DIR} ${FIRMWARE})
target_compile_options(aria_speaker PRIVATE -O2 -Wall -fvisibility=hidden)
set_source_files_properties(${FIRMWARE}/stretch.c ${FIRMWARE}/link_codec.c PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
target_link_libraries(aria_speaker aaudio log m)
target_link_options(aria_speaker PRIVATE -Wl,-z,max-page-size=16384)
