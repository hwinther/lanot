# The host tests in src/firmware/test build image_check.cpp on its own.
idf_component_register(
    SRCS "src/confirm.cpp" "src/image_check.cpp"
    INCLUDE_DIRS include
    REQUIRES prometheus_net prometheus_server
    PRIV_REQUIRES app_update esp_timer
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
