# The console, `stats` and the stores for the device key and the name are those of prometheus_platform_idf. The rest of that component needs ESP-IDF 6.
set(idf_platform ../../../components/prometheus_platform_idf)
idf_component_register(
    SRCS src/hal.cpp src/hal_bus.cpp src/platform.cpp src/static_guards.cpp ${idf_platform}/src/auth_store.cpp
         ${idf_platform}/src/console.cpp ${idf_platform}/src/name_store.cpp ${idf_platform}/src/stats.cpp
    INCLUDE_DIRS include ${idf_platform}/include
    REQUIRES esp8266 freertos prometheus_core
    PRIV_REQUIRES app_update heap log nvs_flash vfs
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)

# static_guards.cpp replaces functions of libstdc++. The linker only takes a file from a library to resolve a name it is
# looking for, and looks through this one before libstdc++, so the name is asked for up front.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __cxa_guard_acquire")
