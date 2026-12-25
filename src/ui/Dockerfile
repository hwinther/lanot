# The web UI. Run from the root of the repository:
#
#   docker build --target test -f src/ui/Dockerfile .
#   docker build --target dist --output src/ui/dist -f src/ui/Dockerfile .
#   docker build --target sim -t lanot-device-sim -f src/ui/Dockerfile .
#
# `test` also fails when the page is over its size budget or test/schema.json is not what the firmware answers.
FROM debian:trixie-20261218-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS sim-build
RUN apt-get update \
    && apt-get install -y --no-install-recommends cmake g++ make \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /repo
COPY src/firmware/components/prometheus_core src/firmware/components/prometheus_core
COPY src/firmware/components/prometheus_server src/firmware/components/prometheus_server
COPY src/firmware/components/prometheus_net src/firmware/components/prometheus_net
COPY src/ui/dev/sim src/ui/dev/sim
RUN cmake -S src/ui/dev/sim -B /build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /build -j"$(nproc)" \
    && /build/device_sim --schema > /schema.json

FROM scratch AS sim-schema
COPY --from=sim-build /schema.json /

FROM node:24.24.0-alpine3.24@sha256:0a86784c21bbebb1d901d01fcfb06659da580c0d7e81a712d93e4fa2fb3a89f0 AS build
WORKDIR /ui
COPY src/ui/package.json src/ui/package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY src/ui/ ./
RUN npm run build

FROM build AS test
COPY --from=sim-schema /schema.json /tmp/schema.json
COPY --from=sim-build /build/device_sim /tmp/device_sim
RUN diff /tmp/schema.json test/schema.json && npm run format:check && DEVICE_SIM=/tmp/device_sim npm test

FROM scratch AS dist
COPY --from=build /ui/dist/ /

# A device without hardware, on port 8080
FROM scratch AS sim
COPY --from=sim-build /build/device_sim /device_sim
COPY --from=build /ui/dist/index.html.gz /index.html.gz
USER 65532
EXPOSE 8080
ENTRYPOINT ["/device_sim", "--page", "/index.html.gz"]
