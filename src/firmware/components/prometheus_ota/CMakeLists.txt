# The host tests in src/firmware/test build everything but the files for one chip on their own.
idf_build_get_property(target IDF_TARGET)
set(shared "src/image_check.cpp" "src/image_trailer.cpp" "src/ota_commands.c" "src/source_store.cpp"
    "src/update_rules.cpp" "src/update_source.cpp")

if(target STREQUAL "esp8266")
    idf_component_register(
        SRCS ${shared} "src/http_head.cpp" "src/signed_update.cpp" "src/trial.cpp" "src/update_esp8266.cpp"
        INCLUDE_DIRS include
        REQUIRES prometheus_core prometheus_net prometheus_server
        PRIV_REQUIRES app_update esp8266 freertos heap log lwip mbedtls nvs_flash spi_flash
    )
    # The stack: src/firmware/test/lx106 measures what the check of an image takes, see the README
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LANOT_OTA_STACK=5120 LANOT_OTA_VERIFY_CHUNK=512
                               LANOT_OTA_MAX_URL=192)
else()
    idf_component_register(
        SRCS ${shared} "src/confirm.cpp" "src/update_idf.cpp"
        INCLUDE_DIRS include
        REQUIRES prometheus_core prometheus_net prometheus_server
        PRIV_REQUIRES app_update esp-tls esp_app_format esp_http_client esp_https_ota esp_partition esp_timer mbedtls nvs_flash
    )
endif()

# The public keys that updates have to be signed with: those in src/firmware/keys, see the README there. With
# -DLANOT_OTA_PUBLIC_KEY=<file>, or several separated by semicolons, those instead, and with OFF none
if(DEFINED LANOT_OTA_PUBLIC_KEY)
    set(key_files "")
    if(LANOT_OTA_PUBLIC_KEY)
        set(key_files "${LANOT_OTA_PUBLIC_KEY}")
    endif()
else()
    file(GLOB key_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/../../keys/*.pub.pem")
endif()
set(public_keys "")
foreach(file IN LISTS key_files)
    get_filename_component(file "${file}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
    idf_build_get_property(python PYTHON)
    execute_process(
        COMMAND ${python} "${CMAKE_CURRENT_LIST_DIR}/../../tools/ota_image.py" public-key "${file}"
        OUTPUT_VARIABLE key ERROR_VARIABLE message RESULT_VARIABLE failed OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(failed)
        message(FATAL_ERROR "Public key for updates: ${message}")
    endif()
    message(STATUS "Updates have to be signed with ${file}")
    list(APPEND public_keys "${key}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
endforeach()
if(NOT public_keys)
    message(STATUS "Building without a public key for updates")
elseif(target STREQUAL "esp8266")
    idf_build_get_property(version PROJECT_VER)
    if(NOT version MATCHES "^v?[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9]+-g[0-9a-f]+)?(-dirty)?$")
        message(FATAL_ERROR "This image would refuse every update, because its version '${version}' has no order. "
                            "It comes from git describe: fetch the tags, or give -DPROJECT_VER=v1.2.3")
    endif()
endif()
string(REPLACE ";" "," public_keys "${public_keys}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE LANOT_OTA_PUBLIC_KEYS="${public_keys}")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
