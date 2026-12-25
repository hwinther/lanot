idf_component_register(
    SRCS app_main.cpp
    PRIV_REQUIRES app_update esp8266 heap log nvs_flash spi_flash
                  prometheus_core prometheus_net prometheus_ota prometheus_platform_esp8266 prometheus_server
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)

set(LANOT_BOARD nodemcu-esp12e CACHE STRING "Board profile to build in, a file name in boards/ without .conf")
set(board_file "${CMAKE_CURRENT_LIST_DIR}/../../boards/${LANOT_BOARD}.conf")
if(NOT EXISTS "${board_file}")
    message(FATAL_ERROR "No board profile '${LANOT_BOARD}': set LANOT_BOARD to a file name in boards/")
endif()

# TEXT adds a terminating zero. The symbol gets its name from the file, so copies give it one that never changes.
configure_file("${board_file}" "${CMAKE_CURRENT_BINARY_DIR}/lanot_board_conf" COPYONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/../../devices/nodetest/nodetest.esp8266.conf"
               "${CMAKE_CURRENT_BINARY_DIR}/lanot_device_conf" COPYONLY)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/lanot_board_conf" TEXT)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/lanot_device_conf" TEXT)
