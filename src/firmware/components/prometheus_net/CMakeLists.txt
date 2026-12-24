# The host tests in test/ build net_machine.cpp, net_text.cpp and net_commands.c on their own.
idf_component_register(
    SRCS "src/net_commands.c" "src/net_idf.cpp" "src/net_machine.cpp" "src/net_text.cpp"
    INCLUDE_DIRS include
    REQUIRES prometheus_core
    PRIV_REQUIRES esp_event esp_netif esp_timer esp_wifi nvs_flash
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
