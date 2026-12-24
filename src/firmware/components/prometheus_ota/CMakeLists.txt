# The host tests in src/firmware/test build image_check.cpp, image_trailer.cpp, ota_commands.c and update_rules.cpp on
# their own.
idf_component_register(
    SRCS "src/confirm.cpp" "src/image_check.cpp" "src/image_trailer.cpp" "src/ota_commands.c" "src/update_idf.cpp"
         "src/update_rules.cpp"
    INCLUDE_DIRS include
    REQUIRES prometheus_core prometheus_net prometheus_server
    PRIV_REQUIRES app_update esp-tls esp_app_format esp_http_client esp_https_ota esp_partition esp_timer mbedtls
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
