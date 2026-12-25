# The console and `stats` are those of prometheus_platform_idf. The rest of that component needs ESP-IDF 6.
set(idf_platform ../../../components/prometheus_platform_idf)
idf_component_register(
    SRCS src/hal.cpp src/platform.cpp ${idf_platform}/src/console.cpp
         ${idf_platform}/src/stats.cpp
    INCLUDE_DIRS include ${idf_platform}/include
    REQUIRES esp8266 freertos prometheus_core
    PRIV_REQUIRES app_update heap log vfs
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
