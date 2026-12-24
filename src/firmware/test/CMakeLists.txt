# Host tests of the platform-free core. Normally run through the Dockerfile next to this file.
cmake_minimum_required(VERSION 3.16)
project(lanot_firmware_tests LANGUAGES C CXX)

option(LANOT_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_compile_options(-Wall -Wextra -Werror)
if(LANOT_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

add_subdirectory(../components/prometheus_core prometheus_core)
enable_testing()

add_executable(unit_test unit_test.cpp c_module.c)
target_link_libraries(unit_test PRIVATE prometheus_core)
add_test(NAME unit COMMAND unit_test)

add_executable(golden_test golden_test.cpp)
target_link_libraries(golden_test PRIVATE prometheus_core)
foreach(tree localtest nodetest quirks values)
  add_test(NAME golden_${tree} COMMAND golden_test ${tree} ${CMAKE_CURRENT_SOURCE_DIR}/golden/${tree}.txt)
endforeach()
