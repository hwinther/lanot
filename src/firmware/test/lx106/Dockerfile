# Runs host tests of the firmware core, drivers and updates on an emulated ESP8266 CPU, compiled with the compiler, C
# library and cryptography of the ESP8266 SDK. Prints the stack and heap that checking a signed image takes. Finds what the host cannot: 32-bit sizes, unaligned access, and gaps in the printf of newlib. QEMU
# has no ESP8266 board, so WiFi, the servers and the SDK itself are not in it. Run from the root of the repository:
#
#   docker build -f src/firmware/test/lx106/Dockerfile .
#
# The build fails if a test fails.
ARG SDK_IMAGE=ghcr.io/hwinther/lanot/esp8266-rtos-sdk:3.4-57350732
FROM ${SDK_IMAGE}
RUN apt-get update \
    && apt-get install -y --no-install-recommends qemu-system-misc \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /firmware
COPY src/firmware/components/prometheus_core components/prometheus_core
COPY src/firmware/components/prometheus_drivers components/prometheus_drivers
COPY src/firmware/components/prometheus_local_events components/prometheus_local_events
COPY src/firmware/components/prometheus_net components/prometheus_net
COPY src/firmware/components/prometheus_server components/prometheus_server
COPY src/firmware/components/prometheus_ota components/prometheus_ota
COPY src/firmware/components/prometheus_platform_idf components/prometheus_platform_idf
COPY src/firmware/boards boards
COPY src/firmware/devices devices
COPY src/firmware/tools tools
COPY src/firmware/esp8266 esp8266
# For sdkconfig.h, so that the SDK's cryptography is tested with the settings of the firmware. A build in the checkout is
# copied along, and is for another path
RUN cd esp8266 && rm -rf sdkconfig build* && idf.py -DPROJECT_VER=v0.0.0 reconfigure
ENV SDKCONFIG_DIR=/firmware/esp8266/build/config
COPY src/firmware/test test
RUN bash test/lx106/run.sh
