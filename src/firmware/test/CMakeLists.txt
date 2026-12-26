# Host tests of the platform-free core and of the servers. Normally run through the Dockerfile next to this file.
cmake_minimum_required(VERSION 3.16)
project(lanot_firmware_tests LANGUAGES C CXX)

option(LANOT_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_compile_options(-Wall -Wextra -Werror)
if(LANOT_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

add_subdirectory(../components/prometheus_core prometheus_core)
add_subdirectory(../components/prometheus_server prometheus_server)
add_subdirectory(../components/prometheus_drivers prometheus_drivers)
add_subdirectory(../components/prometheus_local_events prometheus_local_events)
add_subdirectory(../components/prometheus_battery prometheus_battery)
add_subdirectory(../components/prometheus_bridge prometheus_bridge)
find_package(Threads REQUIRED)
enable_testing()

add_executable(unit_test unit_test.cpp c_module.c)
target_link_libraries(unit_test PRIVATE prometheus_core)
add_test(NAME unit COMMAND unit_test)

add_executable(auth_test auth_test.cpp)
target_link_libraries(auth_test PRIVATE prometheus_core)
add_test(NAME auth COMMAND auth_test)

add_executable(name_test name_test.cpp)
target_link_libraries(name_test PRIVATE prometheus_core)
add_test(NAME name COMMAND name_test)

add_executable(qr_test qr_test.cpp)
target_link_libraries(qr_test PRIVATE prometheus_core)
add_test(NAME qr COMMAND qr_test ${CMAKE_CURRENT_SOURCE_DIR}/golden/qr.txt)

add_executable(bus_test bus_test.cpp)
target_link_libraries(bus_test PRIVATE prometheus_core)
add_test(NAME bus COMMAND bus_test)

add_executable(drivers_test drivers_test.cpp)
target_link_libraries(drivers_test PRIVATE prometheus_drivers)
add_test(NAME drivers COMMAND drivers_test)

add_executable(golden_drivers_test golden_drivers_test.cpp)
target_link_libraries(golden_drivers_test PRIVATE prometheus_drivers)
add_test(NAME golden_drivers COMMAND golden_drivers_test ${CMAKE_CURRENT_SOURCE_DIR}/golden/drivers.txt)

add_executable(golden_test golden_test.cpp)
target_link_libraries(golden_test PRIVATE prometheus_server prometheus_drivers)
foreach(tree localtest nodetest quirks values)
  add_test(NAME golden_${tree} COMMAND golden_test ${tree} ${CMAKE_CURRENT_SOURCE_DIR}/golden/${tree}.txt)
endforeach()
foreach(tree localtest nodetest quirks server)
  add_test(NAME sockets_${tree}
           COMMAND golden_test ${tree} ${CMAKE_CURRENT_SOURCE_DIR}/golden/${tree}.txt --sockets)
endforeach()

add_executable(server_test server_test.cpp)
target_link_libraries(server_test PRIVATE prometheus_server Threads::Threads)
add_test(NAME server COMMAND server_test)

# Where HTTP arguments differ from the Python version on purpose, so there is no golden file
add_executable(url_test url_test.cpp)
target_link_libraries(url_test PRIVATE prometheus_server)
add_test(NAME url COMMAND url_test)

# prometheus_net has host tests of its own; this only needs the module "Network"
set(net ${CMAKE_CURRENT_SOURCE_DIR}/../components/prometheus_net)
set(ota ${CMAKE_CURRENT_SOURCE_DIR}/../components/prometheus_ota)
add_executable(config_test config_test.cpp ${net}/src/net_commands.c ${ota}/src/ota_commands.c ${ota}/src/update_rules.cpp)
target_include_directories(config_test PRIVATE ${net}/include ${ota}/include)
target_link_libraries(config_test PRIVATE prometheus_core prometheus_drivers prometheus_local_events prometheus_bridge)
add_test(NAME config COMMAND config_test ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_executable(image_check_test image_check_test.cpp ${ota}/src/image_check.cpp)
target_include_directories(image_check_test PRIVATE ${net}/include ${ota}/include)
target_link_libraries(image_check_test PRIVATE prometheus_core)
add_test(NAME image_check COMMAND image_check_test)

add_executable(ota_test ota_test.cpp ${ota}/src/ota_commands.c ${ota}/src/update_rules.cpp ${ota}/src/update_source.cpp)
target_include_directories(ota_test PRIVATE ${ota}/include)
target_link_libraries(ota_test PRIVATE prometheus_core)
add_test(NAME ota COMMAND ota_test)

# Keys and signatures are made for the test and thrown away with the build folder
add_test(NAME release COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/release_test.py)
set_tests_properties(release PROPERTIES TIMEOUT 300)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)
add_executable(image_trailer_test image_trailer_test.cpp ${ota}/src/image_trailer.cpp)
target_include_directories(image_trailer_test PRIVATE ${ota}/include)
target_link_libraries(image_trailer_test PRIVATE OpenSSL::Crypto)
target_compile_features(image_trailer_test PRIVATE cxx_std_17)
add_test(NAME image_trailer COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/image_trailer_test.sh
         $<TARGET_FILE:image_trailer_test> ${CMAKE_CURRENT_SOURCE_DIR}/../tools/ota_image.py
         ${CMAKE_CURRENT_SOURCE_DIR}/../keys)

# What ESP8266 does instead of TLS and a bootloader that goes back
add_executable(signed_update_test signed_update_test.cpp ${ota}/src/http_head.cpp ${ota}/src/image_trailer.cpp
               ${ota}/src/signed_update.cpp ${ota}/src/update_rules.cpp)
target_include_directories(signed_update_test PRIVATE ${ota}/include)
target_link_libraries(signed_update_test PRIVATE prometheus_core OpenSSL::Crypto)
add_test(NAME update_files COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/update_files.sh
         ${CMAKE_CURRENT_SOURCE_DIR}/../tools/ota_image.py update_files)
add_test(NAME update_files_clean COMMAND ${CMAKE_COMMAND} -E remove_directory update_files)
add_test(NAME signed_update COMMAND signed_update_test update_files)
set_tests_properties(update_files PROPERTIES FIXTURES_SETUP update_files)
set_tests_properties(update_files_clean PROPERTIES FIXTURES_CLEANUP update_files)
set_tests_properties(signed_update PROPERTIES FIXTURES_REQUIRED update_files TIMEOUT 600)

add_executable(trial_test trial_test.cpp ${ota}/src/image_check.cpp ${ota}/src/trial.cpp)
target_include_directories(trial_test PRIVATE ${net}/include ${ota}/include)
target_link_libraries(trial_test PRIVATE prometheus_core)
add_test(NAME trial COMMAND trial_test)

# A loop that hangs should fail, not stop the build
set_tests_properties(server sockets_localtest sockets_nodetest sockets_quirks sockets_server PROPERTIES TIMEOUT 120)

add_executable(local_events_test local_events_test.cpp)
target_link_libraries(local_events_test PRIVATE prometheus_local_events)
add_test(NAME local_events COMMAND local_events_test)

# Nodes that sleep. The first is the test that came with sensor_logic.c, on its own
add_executable(sensor_logic_test sensor_logic_test.c)
target_link_libraries(sensor_logic_test PRIVATE prometheus_battery)
add_test(NAME sensor_logic COMMAND sensor_logic_test)

add_executable(battery_test battery_test.cpp)
target_link_libraries(battery_test PRIVATE prometheus_battery)
add_test(NAME battery COMMAND battery_test ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_executable(node_update_test node_update_test.cpp)
target_link_libraries(node_update_test PRIVATE prometheus_battery OpenSSL::Crypto)
add_test(NAME node_update COMMAND node_update_test)
set_tests_properties(node_update PROPERTIES TIMEOUT 120)

# The bridge for them, with the real code of a node at the other end
add_executable(bridge_test bridge_test.cpp)
target_link_libraries(bridge_test PRIVATE prometheus_bridge prometheus_battery OpenSSL::Crypto)
add_test(NAME bridge COMMAND bridge_test)
set_tests_properties(bridge PROPERTIES TIMEOUT 300)

# The buses that the ESP8266 has in software
set(esp8266 ${CMAKE_CURRENT_SOURCE_DIR}/../esp8266)
add_executable(bit_bang_test bit_bang_test.cpp)
target_include_directories(bit_bang_test PRIVATE ${esp8266}/components/prometheus_platform_esp8266/src)
target_link_libraries(bit_bang_test PRIVATE prometheus_core)
add_test(NAME bit_bang COMMAND bit_bang_test)

# Everything once more with the limits of the ESP8266 image
file(STRINGS ${esp8266}/CMakeLists.txt esp8266_limits REGEX "\"-DLANOT_[A-Z_]+=[0-9]+\"")
list(TRANSFORM esp8266_limits REPLACE ".*\"-D(LANOT_[A-Z_]+=[0-9]+)\".*" "\\1")
if(NOT esp8266_limits)
  message(FATAL_ERROR "no limits found in ${esp8266}/CMakeLists.txt")
endif()
set(components ${CMAKE_CURRENT_SOURCE_DIR}/../components)
file(GLOB limits_sources ${components}/prometheus_core/src/*.c* ${components}/prometheus_drivers/src/*.c)
add_executable(esp8266_limits_test esp8266_limits_test.cpp ${limits_sources}
               ${components}/prometheus_local_events/src/local_events.cpp ${net}/src/net_commands.c
               ${ota}/src/ota_commands.c ${ota}/src/update_rules.cpp)
target_compile_definitions(esp8266_limits_test PRIVATE ${esp8266_limits})
target_compile_features(esp8266_limits_test PRIVATE c_std_11 cxx_std_17)
target_include_directories(esp8266_limits_test PRIVATE ${components}/prometheus_core/include
    ${components}/prometheus_core/src ${components}/prometheus_drivers/include
    ${components}/prometheus_local_events/include ${components}/prometheus_server/include ${net}/include ${ota}/include)
add_test(NAME esp8266_limits COMMAND esp8266_limits_test ${CMAKE_CURRENT_SOURCE_DIR}/..)

# The clients in deploy/clients against the real servers, see client_test.py
add_executable(nodetest_sim nodetest_sim.cpp ${net}/src/net_commands.c ${ota}/src/ota_commands.c ${ota}/src/update_rules.cpp)
target_include_directories(nodetest_sim PRIVATE ${net}/include ${ota}/include)
target_link_libraries(nodetest_sim PRIVATE prometheus_server prometheus_local_events Threads::Threads)
