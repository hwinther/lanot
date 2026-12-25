# Works both as an ESP-IDF component and as a plain CMake library for the host tests, like prometheus_core.
set(prometheus_battery_sources
    src/battery_config.cpp
    src/battery_node.cpp
    src/climate.cpp
    src/node_protocol.cpp
    src/node_updater.cpp
    src/sensor_logic.c)

if(COMMAND idf_component_register)
    # ESP-IDF builds this folder for every chip, but only ESP32-C6 has battery nodes. The images of other devices do not
    # refer to anything in it, so the linker leaves all of it out of them.
    idf_build_get_property(target IDF_TARGET)
    if(target STREQUAL "esp32c6")
        idf_component_register(
            SRCS ${prometheus_battery_sources} src/low_power_idf.cpp src/node_update_idf.cpp
            INCLUDE_DIRS include
            REQUIRES prometheus_core prometheus_drivers
            PRIV_REQUIRES app_update esp_adc esp_driver_gpio esp_event esp_hw_support esp_netif esp_system esp_timer
                          esp_wifi freertos log nvs_flash prometheus_net prometheus_ota prometheus_platform_idf)
    else()
        idf_component_register(
            SRCS ${prometheus_battery_sources}
            INCLUDE_DIRS include
            REQUIRES prometheus_core prometheus_drivers)
    endif()
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(prometheus_battery LANGUAGES C CXX)

add_library(prometheus_battery STATIC ${prometheus_battery_sources})
target_include_directories(prometheus_battery PUBLIC include)
target_link_libraries(prometheus_battery PUBLIC prometheus_core prometheus_drivers)
target_compile_features(prometheus_battery PUBLIC c_std_11 cxx_std_17)
set_target_properties(prometheus_battery PROPERTIES C_EXTENSIONS OFF CXX_EXTENSIONS OFF)
# ESP-IDF builds without these by default
target_compile_options(prometheus_battery PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
