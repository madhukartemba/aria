cmake_minimum_required(VERSION 3.22)

# Wi-Fi credentials live in sdkconfig.secrets (git-ignored); see README.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.secrets")
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.secrets")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wifi_audio_receiver)
