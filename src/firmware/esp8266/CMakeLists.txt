# Firmware for ESP8266 with ESP8266_RTOS_SDK, see README.md. A project of its own, because ESP-IDF 6 and this SDK differ in
# the components they have, the settings they know and the CMake functions they offer.
cmake_minimum_required(VERSION 3.13)

set(lanot_components "${CMAKE_CURRENT_LIST_DIR}/../components")
# Named one by one: the others in that folder need ESP-IDF 6.
set(EXTRA_COMPONENT_DIRS
    "${lanot_components}/prometheus_core"
    "${lanot_components}/prometheus_drivers"
    "${lanot_components}/prometheus_local_events"
    "${lanot_components}/prometheus_net"
    "${lanot_components}/prometheus_ota"
    "${lanot_components}/prometheus_server")
# Only what is needed. The SDK builds all of its own components otherwise.
set(COMPONENTS main bootloader esptool_py partition_table pthread)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
include("${CMAKE_CURRENT_LIST_DIR}/../tools/version.cmake")

# The SDK builds with gnu++11 and gnu99. The last option wins.
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17" APPEND)
idf_build_set_property(C_COMPILE_OPTIONS "-std=gnu11" APPEND)

# The defaults, in limits.hpp and server_limits.hpp, are for chips with several times the RAM.
# What nodetest.esp8266.conf needs of them is checked by esp8266_limits_test in ../test, which reads them from here.
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_COMMANDS=64" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_KEY=8" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_NODES=18" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_MODULES=20" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_CONFIG_TEXT=896" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_CONFIG_OPTIONS=48" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_BOARD_PINS=20" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_TCP_CLIENTS=1" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_HTTP_CLIENTS=2" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_HTTP_WAITING=2" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_CLIENT_ADDRESSES=4" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_UDP_PEERS=1" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_REPLY=1088" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_MAX_DATAGRAM=512" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_CONSOLE_REPLY=1088" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_CONSOLE_STACK=4096" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_EVENTS_STACK=3072" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "-DLANOT_NEOPIXEL_MAX_COUNT=64" APPEND)

project(lanot-nodetest-esp8266)

# The SDK's pthread component asks the linker for a misspelt symbol, and nvs_flash then lacks the right one.
target_link_libraries(${CMAKE_PROJECT_NAME}.elf "-u pthread_cond_init")

# Unpredictable TCP sequence numbers
idf_component_get_property(lwip_library lwip COMPONENT_LIB)
target_compile_options(${lwip_library} PRIVATE $<$<COMPILE_LANGUAGE:C>:-include>
                       $<$<COMPILE_LANGUAGE:C>:${CMAKE_CURRENT_LIST_DIR}/lwip_hooks/tcp_isn.h>)
