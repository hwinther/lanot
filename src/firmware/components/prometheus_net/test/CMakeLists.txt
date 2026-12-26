# Host tests of everything but the ESP-IDF layer. Normally run through the Dockerfile next to this file.
cmake_minimum_required(VERSION 3.16)
project(prometheus_net_tests LANGUAGES C CXX)

add_compile_options(-Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all)
add_link_options(-fsanitize=address,undefined)
add_subdirectory(../../prometheus_core prometheus_core)

enable_testing()
add_executable(net_test net_test.cpp ../src/net_commands.c ../src/net_link.cpp ../src/net_machine.cpp
               ../src/net_scan.cpp ../src/net_text.cpp)
target_include_directories(net_test PRIVATE ../include ../src)
target_link_libraries(net_test PRIVATE prometheus_core)
add_test(NAME net COMMAND net_test)
