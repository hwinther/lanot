idf_component_register(
    SRCS "app_main.cpp"
    PRIV_REQUIRES app_update esp_app_format esp_partition nvs_flash
                  prometheus_core prometheus_drivers prometheus_local_events prometheus_net prometheus_ota prometheus_platform_idf prometheus_server
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)

set(LANOT_BOARD "" CACHE STRING "Board profile to build in, a file name in boards/ without .conf")
set(board "${LANOT_BOARD}")
if(NOT board)
    set(default_board_esp32 nodemcu-32s)
    set(default_board_esp32c6 esp32-c6-devkitc-1)
    set(default_board_esp32s31 esp32-s31-coreboard)
    set(board "${default_board_${IDF_TARGET}}")
endif()
set(board_file "${CMAKE_CURRENT_LIST_DIR}/../../../boards/${board}.conf")
if(NOT board OR NOT EXISTS "${board_file}")
    message(FATAL_ERROR "No board profile '${board}' for ${IDF_TARGET}: set LANOT_BOARD to a file name in boards/")
endif()

# The name also goes into the image on its own, for updates: see prometheus_ota/board.hpp
target_compile_definitions(${COMPONENT_LIB} PRIVATE LANOT_BOARD_NAME="${board}")

# TEXT adds a terminating zero. The names are the same for every board and device.
target_add_binary_data(${COMPONENT_LIB} "${board_file}" TEXT RENAME_TO lanot_board_conf)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../nodetest.conf" TEXT RENAME_TO lanot_device_conf)
