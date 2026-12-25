idf_component_register(
    SRCS "app_main.cpp"
    PRIV_REQUIRES esp_app_format esp_system esp_timer log
                  prometheus_battery prometheus_core prometheus_platform_idf
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)

if(NOT IDF_TARGET STREQUAL "esp32c6")
    message(FATAL_ERROR "room-sensor is for esp32c6, not for ${IDF_TARGET}: battery nodes use its wake-up pins")
endif()

set(LANOT_BOARD "" CACHE STRING "Board profile to build in, a file name in boards/ without .conf")
set(board "${LANOT_BOARD}")
if(NOT board)
    set(board xiao-esp32c6)
endif()
set(board_file "${CMAKE_CURRENT_LIST_DIR}/../../../boards/${board}.conf")
if(NOT EXISTS "${board_file}")
    message(FATAL_ERROR "No board profile '${board}': set LANOT_BOARD to a file name in boards/")
endif()

# Every node has a room of its own, and the address of the bridge does not belong in this repository.
set(LANOT_CONF "" CACHE STRING "The configuration to build in, an absolute path. Empty: the example for the board")
set(conf "${LANOT_CONF}")
if(NOT conf)
    set(conf "${CMAKE_CURRENT_LIST_DIR}/../room-sensor.${board}.conf")
    message(WARNING "LANOT_CONF is not set. This image has the example ${conf}, which has no address of a bridge: it "
                    "starts, says so and does nothing else.")
endif()
if(NOT EXISTS "${conf}")
    message(FATAL_ERROR "There is no configuration ${conf}: set LANOT_CONF to the absolute path of one")
endif()
message(STATUS "room-sensor: board ${board}, configuration ${conf}")

# TEXT adds a terminating zero.
target_add_binary_data(${COMPONENT_LIB} "${board_file}" TEXT RENAME_TO lanot_board_conf)
target_add_binary_data(${COMPONENT_LIB} "${conf}" TEXT RENAME_TO lanot_device_conf)
