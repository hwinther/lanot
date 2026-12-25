idf_component_register(
    SRCS app_main.cpp
    PRIV_REQUIRES app_update esp8266 heap log nvs_flash spi_flash
                  prometheus_core prometheus_drivers prometheus_local_events prometheus_net prometheus_ota
                  prometheus_platform_esp8266 prometheus_server
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)

set(LANOT_BOARD nodemcu-esp12e CACHE STRING "Board profile to build in, a file name in boards/ without .conf")
set(board_file "${CMAKE_CURRENT_LIST_DIR}/../../boards/${LANOT_BOARD}.conf")
if(NOT EXISTS "${board_file}")
    message(FATAL_ERROR "No board profile '${LANOT_BOARD}': set LANOT_BOARD to a file name in boards/")
endif()

# The name also goes into the image on its own, for updates: see prometheus_ota/board.hpp
target_compile_definitions(${COMPONENT_LIB} PRIVATE LANOT_BOARD_NAME="${LANOT_BOARD}")

# TEXT adds a terminating zero. The symbol gets its name from the file, so copies give it one that never changes.
configure_file("${board_file}" "${CMAKE_CURRENT_BINARY_DIR}/lanot_board_conf" COPYONLY)
# The device configuration stays in RAM as text. Without the comments, but with their lines, for the numbers in errors.
set(device_file "${CMAKE_CURRENT_LIST_DIR}/../../devices/nodetest/nodetest.esp8266.conf")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${device_file}")
file(READ "${device_file}" device_conf)
string(REGEX REPLACE "(^|\n)[#;][^\n]*" "\\1" device_conf "${device_conf}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/lanot_device_conf" "${device_conf}")
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/lanot_board_conf" TEXT)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/lanot_device_conf" TEXT)
