idf_component_register(
    SRCS src/auth_store.cpp src/console.cpp src/hal.cpp src/hal_bus.cpp src/name_store.cpp src/platform.cpp src/stats.cpp
    INCLUDE_DIRS include
    REQUIRES esp_adc esp_driver_i2c prometheus_core
    PRIV_REQUIRES esp_app_format esp_driver_gpio esp_driver_rmt esp_driver_uart esp_driver_usb_serial_jtag esp_hw_support esp_timer heap nvs_flash
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
