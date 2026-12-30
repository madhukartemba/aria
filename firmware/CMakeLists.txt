cmake_minimum_required(VERSION 3.22)

# "1.2.3", or "1.2.3-4-gabcdef" for the fourth commit after it: update_core.c compares it with the newest release.
if(DEFINED ENV{ARIA_VERSION})
    set(PROJECT_VER "$ENV{ARIA_VERSION}")
else()
    execute_process(COMMAND git describe --tags --match "fw-v*" --dirty WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
                    OUTPUT_VARIABLE PROJECT_VER OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    string(REGEX REPLACE "^fw-v" "" PROJECT_VER "${PROJECT_VER}")
    if(NOT PROJECT_VER)
        set(PROJECT_VER "0.0.0-dev")
    endif()
    # Look again after a commit, or the next build would still have the old name
    execute_process(COMMAND git rev-parse --path-format=absolute --git-path logs/HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
                    OUTPUT_VARIABLE GIT_LOG OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(GIT_LOG AND EXISTS "${GIT_LOG}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GIT_LOG}")
    endif()
endif()

# idf.py -B build-modules -D ARIA_BOARD=modules build: for hardware/s3-modules
if(ARIA_BOARD)
    if(NOT SDKCONFIG)   # a release has one of its own, without the credentials
        set(SDKCONFIG "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.${ARIA_BOARD}")
    endif()
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.defaults.${ARIA_BOARD}")
else()
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
endif()

# Wi-Fi credentials live in sdkconfig.secrets (git-ignored); see README. Never in a release, which everybody can read.
if(NOT DEFINED ENV{ARIA_RELEASE} AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.secrets")
    list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.secrets")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Every chip has its own list of component versions (it names the chip).
if(IDF_TARGET AND NOT IDF_TARGET STREQUAL "esp32s3")
    idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.lock.${IDF_TARGET}")
endif()

project(aria)

# lwIP remembers the hardware addresses of only 10 neighbours, and menuconfig has no option for
# it. Sending to more in turn, as to a big group, makes it ask for one with a broadcast before
# nearly every packet: over a thousand a second.
idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
target_compile_definitions(${lwip_lib} PUBLIC ARP_TABLE_SIZE=32)

# Espressif builds its Bluetooth stack with -Og; our -O2 finds a warning in it that counts as an error.
idf_build_get_property(target IDF_TARGET)
if(target STREQUAL "esp32s31" OR CONFIG_ARIA_BOARD_MODULES)
    idf_component_get_property(bt_lib bt COMPONENT_LIB)
    target_compile_options(${bt_lib} PRIVATE -Wno-error=stringop-truncation)
endif()
