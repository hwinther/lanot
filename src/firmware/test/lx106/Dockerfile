# Runs host tests of the firmware core and drivers on an emulated ESP8266 CPU, compiled with the compiler and C library
# of the ESP8266 SDK. Finds what the host cannot: 32-bit sizes, unaligned access, and gaps in the printf of newlib. QEMU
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
COPY src/firmware/test test
RUN bash test/lx106/run.sh
