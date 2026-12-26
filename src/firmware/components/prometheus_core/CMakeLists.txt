# Works both as an ESP-IDF component and as a plain CMake library for the host tests.
set(prometheus_core_sources
    src/args.cpp
    src/auth.cpp
    src/builtin_nodes.c
    src/bus.cpp
    src/c_api.cpp
    src/command_table.cpp
    src/config.cpp
    src/device_name.cpp
    src/dispatcher.cpp
    src/frame.cpp
    src/json.cpp
    src/json_api.cpp
    src/modules.cpp
    src/node.cpp
    src/qr.cpp
    src/reply.cpp
    src/schema.cpp
    src/sha256.cpp
    src/stats.cpp
    src/url_decode.cpp)

# Not ESP_PLATFORM: ESP8266_RTOS_SDK does not set it yet when it scans the requirements of components
if(COMMAND idf_component_register)
    idf_component_register(SRCS ${prometheus_core_sources} INCLUDE_DIRS include)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(prometheus_core LANGUAGES C CXX)

add_library(prometheus_core STATIC ${prometheus_core_sources})
target_include_directories(prometheus_core PUBLIC include)
target_compile_features(prometheus_core PUBLIC c_std_11 cxx_std_17)
set_target_properties(prometheus_core PROPERTIES C_EXTENSIONS OFF CXX_EXTENSIONS OFF)
# ESP-IDF builds without these by default
target_compile_options(prometheus_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
