# Build image for the C/C++ firmware in src/firmware (docs/cpp-firmware-plan.md).
# The MicroPython port has its own image on ESP-IDF 5.5.x, see ../esp32/Dockerfile.
FROM debian:13-slim AS base

LABEL maintainer="Hans Christian Winther-Sørensen <hwinther@gmail.com>"

# Outside $HOME on purpose: GitHub Actions container jobs change HOME, and the default is ~/.espressif.
ENV IDF_PATH=/opt/sdk/esp-idf \
    IDF_TOOLS_PATH=/opt/sdk/espressif

RUN apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      ca-certificates git libusb-1.0-0 python3 python3-venv && \
    rm -rf /var/lib/apt/lists/*

FROM base AS esp-idf

ARG ESP_IDF_VERSION=v6.1.1
RUN git clone --depth=1 --shallow-submodules --recursive -b "${ESP_IDF_VERSION}" \
      https://github.com/espressif/esp-idf.git "$IDF_PATH"

# Only the chips the firmware is built for. Note that this selects toolchains, not chips: any target that
# uses the same toolchains also builds.
ARG IDF_INSTALL_TARGETS=esp32,esp32c6,esp32s31
RUN python3 "$IDF_PATH/tools/idf_tools.py" --non-interactive install --targets="${IDF_INSTALL_TARGETS}" required && \
    python3 "$IDF_PATH/tools/idf_tools.py" --non-interactive install cmake ninja && \
    python3 "$IDF_PATH/tools/idf_tools.py" --non-interactive install-python-env && \
    rm -rf "$IDF_TOOLS_PATH/dist"

FROM base AS final

COPY --from=esp-idf /opt/sdk /opt/sdk

# The Python packages were installed against the constraints file above; no need to check and download it
# again every time a container starts.
ENV IDF_PYTHON_CHECK_CONSTRAINTS=no

ENTRYPOINT ["/bin/bash", "-c", "source \"$IDF_PATH/export.sh\" >&2 && exec \"$@\"", "--"]
CMD ["/bin/bash"]
