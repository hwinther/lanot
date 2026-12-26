# The firmware core and servers with made-up hardware, as a Linux program. Built by ../../Dockerfile.
cmake_minimum_required(VERSION 3.16)
project(lanot_device_sim LANGUAGES C CXX)

add_compile_options(-Wall -Wextra -Werror)
set(components ${CMAKE_CURRENT_SOURCE_DIR}/../../../firmware/components)
add_subdirectory(${components}/prometheus_core prometheus_core)
add_subdirectory(${components}/prometheus_server prometheus_server)

set(net ${components}/prometheus_net)
add_executable(device_sim device_sim.cpp sim_net.cpp
               ${net}/src/net_commands.c ${net}/src/net_link.cpp ${net}/src/net_machine.cpp ${net}/src/net_scan.cpp
               ${net}/src/net_text.cpp)
target_include_directories(device_sim PRIVATE ${net}/include ${net}/src)
target_link_libraries(device_sim PRIVATE prometheus_server -static)
