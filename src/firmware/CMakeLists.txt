# ESP-IDF project for the C/C++ firmware, see docs/cpp-firmware-plan.md and README.md.
cmake_minimum_required(VERSION 3.22)

set(LANOT_DEVICE "nodetest" CACHE STRING "Device to build, a folder name under devices/")

set(lanot_device_dir "${CMAKE_CURRENT_LIST_DIR}/devices/${LANOT_DEVICE}")
if(NOT EXISTS "${lanot_device_dir}/main/CMakeLists.txt")
    message(FATAL_ERROR "Unknown LANOT_DEVICE '${LANOT_DEVICE}': ${lanot_device_dir}/main does not exist")
endif()

# ESP-IDF picks up everything under components/ by itself; only the device's main component has to be named.
set(EXTRA_COMPONENT_DIRS "${lanot_device_dir}/main")
set(SDKCONFIG_DEFAULTS "${lanot_device_dir}/sdkconfig.defaults")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lanot-${LANOT_DEVICE})
