# Works both as an ESP-IDF component and as a plain CMake library for the host tests.
set(prometheus_server_sources
    src/favicon.cpp
    src/http_client.cpp
    src/http_request.cpp
    src/network_server.cpp
    src/rate_limiter.cpp
    src/send_buffer.cpp
    src/socket_util.cpp
    src/tcp_client.cpp)

# Not ESP_PLATFORM: ESP8266_RTOS_SDK does not set it yet when it scans the requirements of components
if(COMMAND idf_component_register)
    idf_component_register(
        SRCS ${prometheus_server_sources} src/server_task.cpp
        INCLUDE_DIRS include
        REQUIRES prometheus_core lwip
        PRIV_REQUIRES freertos log)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(prometheus_server LANGUAGES CXX)

add_library(prometheus_server STATIC ${prometheus_server_sources})
target_include_directories(prometheus_server PUBLIC include)
target_link_libraries(prometheus_server PUBLIC prometheus_core)
target_compile_features(prometheus_server PUBLIC cxx_std_17)
set_target_properties(prometheus_server PROPERTIES CXX_EXTENSIONS OFF)
# ESP-IDF builds without these by default
target_compile_options(prometheus_server PRIVATE -fno-exceptions -fno-rtti)
