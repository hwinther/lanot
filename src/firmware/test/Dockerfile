# Host tests of the firmware core and servers, and of the configuration files. Run from the root of the repository:
#
#   docker build --target test -f src/firmware/test/Dockerfile .
#
# The build fails if a test fails.
FROM debian:trixie-20261218-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979 AS tools
RUN apt-get update \
    && apt-get install -y --no-install-recommends cmake g++ libssl-dev make openssl python3 \
    && rm -rf /var/lib/apt/lists/*

FROM tools AS test
WORKDIR /repo
# The golden files must be what the Python implementation answers today.
COPY tools/micropython-mockup tools/micropython-mockup
COPY src/core src/core
COPY src/devices/cpython-local-test src/devices/cpython-local-test
COPY src/devices/esp8266-nodetest/nodetest.py src/devices/esp8266-nodetest/nodetest.py
COPY src/firmware/test/dump_golden.py src/firmware/test/dump_drivers.py src/firmware/test/
COPY src/firmware/test/python_drivers src/firmware/test/python_drivers
COPY tools/hdc1080 tools/hdc1080
COPY src/firmware/components/prometheus_drivers/src/font8x8.c src/firmware/components/prometheus_drivers/src/font8x8.c
COPY src/firmware/test/golden src/firmware/test/golden
RUN python3 src/firmware/test/dump_golden.py --check && python3 src/firmware/test/dump_drivers.py --check

COPY src/firmware/components/prometheus_core src/firmware/components/prometheus_core
COPY src/firmware/components/prometheus_server src/firmware/components/prometheus_server
COPY src/firmware/components/prometheus_net src/firmware/components/prometheus_net
COPY src/firmware/components/prometheus_drivers src/firmware/components/prometheus_drivers
COPY src/firmware/components/prometheus_local_events src/firmware/components/prometheus_local_events
COPY src/firmware/components/prometheus_ota src/firmware/components/prometheus_ota
COPY src/firmware/components/prometheus_battery src/firmware/components/prometheus_battery
COPY src/firmware/components/prometheus_bridge src/firmware/components/prometheus_bridge
COPY src/firmware/boards src/firmware/boards
COPY src/firmware/devices src/firmware/devices
COPY src/firmware/test src/firmware/test
COPY src/firmware/tools src/firmware/tools
COPY src/firmware/keys src/firmware/keys
COPY src/firmware/esp8266 src/firmware/esp8266
RUN cmake -S src/firmware/test -B /build/release -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /build/release -j"$(nproc)" \
    && ctest --test-dir /build/release --verbose
COPY deploy deploy
COPY test/clients test/clients
RUN python3 src/firmware/test/client_test.py /build/release/nodetest_sim
RUN cmake -S src/firmware/test -B /build/sanitize -DCMAKE_BUILD_TYPE=Debug -DLANOT_SANITIZE=ON \
    && cmake --build /build/sanitize -j"$(nproc)" \
    && ctest --test-dir /build/sanitize --verbose

# Not part of the tests, because of its size: the page in src/gui/html5ui, in a browser. No network, since the page also
# looks for a real host.
FROM test AS html5ui
RUN apt-get update \
    && apt-get install -y --no-install-recommends chromium chromium-driver python3-selenium \
    && rm -rf /var/lib/apt/lists/*
COPY src/gui/html5ui src/gui/html5ui
RUN --network=none python3 src/firmware/test/html5ui_test.py /build/release/nodetest_sim /html5ui.png

# Not part of the tests: compiles the core and servers with GCC 8, the generation of compiler that the ESP8266 SDK uses.
FROM gcc:8.5.0@sha256:75dc6591489c16fd0c6ef4185df7b3aab07e678762ddfc4bc11d2978560f4f72 AS gcc8
COPY src/firmware/components/prometheus_core /core
COPY src/firmware/components/prometheus_server /server
COPY src/firmware/components/prometheus_drivers /drivers
COPY src/firmware/components/prometheus_local_events /local_events
RUN mkdir /out && cd /out \
    && g++ -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -I/core/include -c /core/src/*.cpp \
    && g++ -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -I/core/include -I/server/include \
        -c $(ls /server/src/*.cpp | grep -v -e embedded_page -e server_task) \
    && gcc -std=c11 -Wall -Wextra -Werror -I/core/include -c /core/src/*.c \
    && gcc -std=c11 -Wall -Wextra -Werror -I/core/include -I/drivers/include -c /drivers/src/*.c \
    && g++ -std=c++17 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -I/core/include -I/drivers/include \
        -I/local_events/include -c /local_events/src/local_events.cpp \
    && size *.o
