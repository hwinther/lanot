# Works both as an ESP-IDF component and as a plain CMake library for the host tests, like prometheus_core.
set(prometheus_drivers_sources
    src/ads1115.c
    src/bmp280.c
    src/ccs811.c
    src/dht.c
    src/drivers.c
    src/ds1307.c
    src/ds18x20.c
    src/font8x8.c
    src/hdc1080.c
    src/max7219.c
    src/nano.c
    src/neopixel.c
    src/ssd1306.c)

# Not ESP_PLATFORM: ESP8266_RTOS_SDK does not set it yet when it scans the requirements of components
if(COMMAND idf_component_register)
    idf_component_register(SRCS ${prometheus_drivers_sources} INCLUDE_DIRS include REQUIRES prometheus_core)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(prometheus_drivers LANGUAGES C)

add_library(prometheus_drivers STATIC ${prometheus_drivers_sources})
target_include_directories(prometheus_drivers PUBLIC include)
target_link_libraries(prometheus_drivers PUBLIC prometheus_core m)
target_compile_features(prometheus_drivers PUBLIC c_std_11)
set_target_properties(prometheus_drivers PROPERTIES C_EXTENSIONS OFF)
