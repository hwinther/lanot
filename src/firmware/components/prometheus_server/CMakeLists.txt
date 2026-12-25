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
        SRCS ${prometheus_server_sources} src/embedded_page.cpp src/server_task.cpp
        INCLUDE_DIRS include
        REQUIRES prometheus_core lwip
        PRIV_REQUIRES freertos log)

    # The web UI is built by src/ui/Dockerfile, because there is no Node.js here. See src/firmware/README.md.
    set(LANOT_WEB_UI "" CACHE STRING
        "The index.html.gz to serve. Empty: src/ui/dist/index.html.gz if it is there. OFF: none")
    get_filename_component(web_ui "${CMAKE_CURRENT_LIST_DIR}/../../../ui/dist/index.html.gz" ABSOLUTE)
    if(LANOT_WEB_UI)
        set(web_ui "${LANOT_WEB_UI}")
        if(NOT EXISTS "${web_ui}")
            message(FATAL_ERROR "LANOT_WEB_UI: there is no ${web_ui}")
        endif()
    elseif(NOT LANOT_WEB_UI STREQUAL "")
        set(web_ui "")
        message(STATUS "Building without the web UI")
    elseif(NOT EXISTS "${web_ui}")
        message(WARNING "Building without the web UI, because there is no ${web_ui}. The device will answer 404 at /. "
                        "src/firmware/README.md tells how to build it.")
        set(web_ui "")
    endif()
    if(web_ui)
        file(READ "${web_ui}" magic LIMIT 2 HEX)
        if(NOT magic STREQUAL "1f8b")
            message(FATAL_ERROR "LANOT_WEB_UI: ${web_ui} is not a gzip file")
        endif()
        # The symbols get their names from the file
        configure_file("${web_ui}" "${CMAKE_CURRENT_BINARY_DIR}/lanot_web_page" COPYONLY)
        target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_BINARY_DIR}/lanot_web_page" BINARY)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE LANOT_HAS_WEB_PAGE)
    endif()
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
