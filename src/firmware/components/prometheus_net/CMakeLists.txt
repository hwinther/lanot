# The host tests in test/ build net_link.cpp, net_machine.cpp, net_scan.cpp, net_text.cpp and net_commands.c on their own.
idf_build_get_property(target IDF_TARGET)
if(target STREQUAL "esp8266")
    set(platform_source src/net_esp8266.cpp)
    set(platform_requires esp8266 esp_event freertos log nvs_flash tcpip_adapter)
else()
    set(platform_source src/net_idf.cpp)
    set(platform_requires esp_event esp_netif esp_timer esp_wifi nvs_flash)
endif()
idf_component_register(
    SRCS "src/net_commands.c" ${platform_source} "src/net_link.cpp" "src/net_machine.cpp" "src/net_scan.cpp"
         "src/net_text.cpp"
    INCLUDE_DIRS include
    REQUIRES prometheus_core
    PRIV_REQUIRES ${platform_requires}
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
