# Works both as an ESP-IDF component and as a plain CMake library for the host tests.
# Not ESP_PLATFORM: ESP8266_RTOS_SDK does not set it yet when it scans the requirements of components
if(COMMAND idf_component_register)
    idf_component_register(
        SRCS src/local_events.cpp src/local_events_task.cpp
        INCLUDE_DIRS include
        REQUIRES prometheus_core
        PRIV_REQUIRES freertos prometheus_drivers)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(prometheus_local_events LANGUAGES CXX)

add_library(prometheus_local_events STATIC src/local_events.cpp)
target_include_directories(prometheus_local_events PUBLIC include)
target_link_libraries(prometheus_local_events PUBLIC prometheus_core prometheus_drivers)
target_compile_features(prometheus_local_events PUBLIC cxx_std_17)
set_target_properties(prometheus_local_events PROPERTIES CXX_EXTENSIONS OFF)
# ESP-IDF builds without these by default
target_compile_options(prometheus_local_events PRIVATE -fno-exceptions -fno-rtti)
