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
include("${CMAKE_CURRENT_LIST_DIR}/tools/version.cmake")
include("${lanot_device_dir}/device.cmake" OPTIONAL) # settings of the build that only this device has
project(lanot-${LANOT_DEVICE})

if(LANOT_NO_UPDATES) # set in device.cmake
    return()
endif()

# What devices download: the image with a trailer, see components/prometheus_ota/FORMAT.md. Not signed; that is a step of
# its own. The other .bin files are for flashing over USB.
idf_build_get_property(python PYTHON)
idf_build_get_property(project_bin PROJECT_BIN)
set(app_image "${CMAKE_BINARY_DIR}/${project_bin}")
set(ota_image "${CMAKE_BINARY_DIR}/${CMAKE_PROJECT_NAME}-${IDF_TARGET}.ota.bin")
add_custom_target(ota_image ALL
    COMMAND ${python} "${CMAKE_CURRENT_LIST_DIR}/tools/ota_image.py" pack "${app_image}" "${ota_image}"
    BYPRODUCTS "${ota_image}"
    VERBATIM)
add_dependencies(ota_image gen_project_binary)
