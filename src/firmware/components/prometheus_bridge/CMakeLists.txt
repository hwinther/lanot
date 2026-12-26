# Works both as an ESP-IDF component and as a plain CMake library for the host tests, like prometheus_core.
set(prometheus_bridge_sources src/bridge.cpp src/bridge_module.cpp)

if(COMMAND idf_component_register)
    # ESP-IDF builds this folder for every device. The images without a bridge do not refer to anything in it, so the linker
    # leaves all of it out of them.
    idf_component_register(
        SRCS ${prometheus_bridge_sources} src/bridge_task.cpp
        INCLUDE_DIRS include
        REQUIRES prometheus_battery prometheus_core
        PRIV_REQUIRES esp_hw_support esp_timer esp_wifi freertos log nvs_flash)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(prometheus_bridge LANGUAGES CXX)

add_library(prometheus_bridge STATIC ${prometheus_bridge_sources})
target_include_directories(prometheus_bridge PUBLIC include)
target_link_libraries(prometheus_bridge PUBLIC prometheus_battery prometheus_core)
target_compile_features(prometheus_bridge PUBLIC cxx_std_17)
set_target_properties(prometheus_bridge PROPERTIES CXX_EXTENSIONS OFF)
# ESP-IDF builds without these by default
target_compile_options(prometheus_bridge PRIVATE -fno-exceptions -fno-rtti)
