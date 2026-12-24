# Host tests of the network component. Run from the root of the repository:
#
#   docker build -f src/firmware/components/prometheus_net/test/Dockerfile .
#
# The build fails if a test fails.
FROM debian:trixie-20261218-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979
RUN apt-get update \
    && apt-get install -y --no-install-recommends cmake g++ make \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /repo/src/firmware/components
COPY src/firmware/components/prometheus_core prometheus_core
COPY src/firmware/components/prometheus_net prometheus_net
RUN cmake -S prometheus_net/test -B /build -DCMAKE_BUILD_TYPE=Debug \
    && cmake --build /build -j"$(nproc)" \
    && ctest --test-dir /build --verbose
