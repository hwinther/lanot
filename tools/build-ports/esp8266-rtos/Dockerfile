# Build image for the C/C++ firmware on ESP8266 (docs/esp8266-port-findings.md).
# The MicroPython port has its own image, see ../esp8266/build.sh and publish-esp-open-sdk.yml.
FROM debian:bookworm-20261218-slim@sha256:8fc23199a66929a35c183c2592c022cd5a99f07fd512fc0e1b9cee4b7329fe2c AS base

LABEL maintainer="Hans Christian Winther-Sørensen <hwinther@gmail.com>"

ENV IDF_PATH=/opt/sdk/ESP8266_RTOS_SDK

# cmake, ninja, make, gperf, flex and bison are what the SDK builds with. git: it asks for its own version and that of
# the project.
RUN apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      bison ca-certificates cmake flex git gperf make ninja-build python3 python3-venv && \
    rm -rf /var/lib/apt/lists/*

FROM base AS sdk

RUN apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends curl && \
    rm -rf /var/lib/apt/lists/*

# A commit of release/v3.4, because the tag v3.4 (2021) lacks fixes that matter. A commit ID also is a checksum of the
# source and of the submodules. The version is what "git describe" says with the full history, and ends up in the
# firmware; the checkout is too shallow to find it by itself.
ARG SDK_COMMIT=57350732cb9f4db41d29352a614c21d58e357f3d
ARG SDK_VERSION=v3.4-114-g57350732
RUN git init -q "$IDF_PATH" && \
    cd "$IDF_PATH" && \
    git remote add origin https://github.com/espressif/ESP8266_RTOS_SDK.git && \
    git fetch -q --depth=1 origin "$SDK_COMMIT" && \
    git -c advice.detachedHead=false checkout -q FETCH_HEAD && \
    test "$(git rev-parse HEAD)" = "$SDK_COMMIT" && \
    git submodule update --init --depth=1 && \
    echo "$SDK_VERSION" > version.txt

# Address and SHA-256 from tools/tools.json in the SDK.
ARG TOOLCHAIN_URL=https://dl.espressif.com/dl/xtensa-lx106-elf-gcc8_4_0-esp-2020r3-linux-amd64.tar.gz
ARG TOOLCHAIN_SHA256=0a1804b5e2231c6db8b72af6bc2a0f9a5b6994cfba29956d412651109f13fe7e
RUN curl -fsSL -o /tmp/toolchain.tar.gz "$TOOLCHAIN_URL" && \
    echo "$TOOLCHAIN_SHA256  /tmp/toolchain.tar.gz" | sha256sum -c - && \
    tar -xzf /tmp/toolchain.tar.gz -C /opt/sdk && \
    rm /tmp/toolchain.tar.gz

COPY requirements.txt /tmp/requirements.txt
RUN python3 -m venv /opt/sdk/python && \
    /opt/sdk/python/bin/pip install --no-cache-dir --require-hashes --only-binary :all: -r /tmp/requirements.txt

FROM base AS final

COPY --from=sdk /opt/sdk /opt/sdk

ENV PATH=/opt/sdk/python/bin:/opt/sdk/xtensa-lx106-elf/bin:/opt/sdk/ESP8266_RTOS_SDK/tools:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

CMD ["/bin/bash"]
