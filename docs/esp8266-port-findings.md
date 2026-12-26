# ESP8266 port: findings

A feasibility check for track D of the [C/C++ firmware plan](cpp-firmware-plan.md), done on 2026-12-24 against
commit `52fdf21`. The core and the servers were built into a flashable ESP8266 image, and the core was run in an
emulator. **Nothing was run on an ESP8266, and no image was booted.** Estimates are marked as such.

## Verdict: go, with limits

- **Boards with 4 MB flash: go.** Core and servers need two small source changes, both made together with this
  document. An image with WiFi, servers, console and TLS OTA is 612 KiB and fits two OTA slots of 960 KiB.
- **Boards with 1 MB flash: no.** The same image does not fit two OTA slots. Keep MicroPython on them.
- **RAM is the limit that decides how much the device can do**, not flash. The default limits leave an estimated
  16 KiB of heap, too little for TLS. ESP8266-sized limits leave about 39 KiB (estimate).
- It does not have to happen soon. The SDK is alive but only just, and each new board on ESP32-C6 makes the port
  less useful. The boards in use keep working on MicroPython.

Before more than the first step is built, measure free heap and one TLS download on a real board. That is the main
thing this check could not answer.

## SDK

| Option | State on 2026-12-24 | Fits our code |
|---|---|---|
| **ESP8266_RTOS_SDK**, `release/v3.4` | Last release v3.4, 2021-04-08. Last commit on the branch 2026-07-08, 114 commits after the tag | Yes: FreeRTOS, BSD sockets, ESP-IDF style API |
| ESP8266 Arduino core | Last release 3.1.2, 2023-03-20. `master` active, last commit 2026-11-18 | No: lwIP is built without sockets and without an OS (`LWIP_SOCKET 0`, `NO_SYS 1` in 3.1.2). The servers would have to be rewritten |
| ESP8266_NONOS_SDK | Last release v3.0.6, 2024-06-27 | No: no FreeRTOS and no sockets |
| PlatformIO `espressif8266` | Last release 4.2.1, 2023-07-19 | A wrapper around the three above; adds nothing here |

**Use ESP8266_RTOS_SDK, pinned to a commit of `release/v3.4`, not to the tag v3.4.** The branch has fixes from after the
tag that matter: mbedTLS 3.6.3 (2025-04) and a scan error with WPA2/WPA3 access points (2026-07).

What is in commit `57350732cb9f4db41d29352a614c21d58e357f3d`:

| Part | Version |
|---|---|
| Compiler | GCC 8.4.0 (`esp-2020r3-49-gd5524c1`). C++17 language support is complete enough for us; the SDK default is `gnu++11` |
| FreeRTOS | 10.0.1, with one core and no `xTaskCreatePinnedToCore` |
| lwIP | 2.1.3, with sockets and `select()` through the VFS |
| mbedTLS | 2.16.5 by default, 3.6.3 as an option |
| OTA | `esp_ota_ops` and `esp_https_ota`, two slots. **No rollback** in the bootloader |

Maintenance is thin: the branch got one fix in 2026, for the scan error. The SDK's support policy gives a release 18 months, or
30 if it is a long-term one, so v3.4 is past its period either way. mbedTLS upstream is at 3.6.8 (2026-11-16), so the
SDK is five patch releases behind. Espressif lists ESP8266 with "at least 15 years" from 2014-01-01.

## Does the code build?

Yes. Changes to `prometheus_core` and `prometheus_server`:

| Problem | Fix |
|---|---|
| The SDK scans component requirements before it sets `ESP_PLATFORM`, so the CMake files took the host branch and stopped at `project()` | Test for the command `idf_component_register` instead |
| `tskNO_AFFINITY` and `xTaskCreatePinnedToCore` do not exist | `start_server_task()` uses `xTaskCreate`. The `core` option is gone; nothing used it, and its default meant the same |

No other source change was needed. Language features, `<atomic>`, `<algorithm>`, exceptions and RTTI turned off,
`fcntl`, `select`, `clock_gettime(CLOCK_MONOTONIC)`, `getsockname` and `MSG_NOSIGNAL` all compile and link as they are.
String constants in flash need no `PROGMEM`-style handling either: the SDK has an exception handler for byte reads
from flash. They are slow, which was not measured.

Settings the ESP8266 project needs:

- `-std=gnu++17` and `-std=gnu11`, appended after the SDK's own.
- **`CONFIG_NEWLIB_NANO_FORMAT=n`.** See below; the default gives wrong answers without any error.
- `-u pthread_cond_init` when linking. The SDK's `pthread` component forces a misspelt symbol, and its own
  `nvs_flash` then fails to link.
- **Our own guards for function-local statics**, `static_guards.cpp` in the platform component. `pthread_once()` in this
  SDK never calls the function it is given, and libstdc++ makes the lock for `static Device device;` in a function with
  it. Found on the first boot on a board: the image called `abort()` right after its first log lines, in a loop. The
  build and the emulated CPU cannot show this, because neither runs the SDK's start-up. Nothing else in the image calls
  `pthread_once()`, with the drivers in it neither; code that does, `std::call_once` for one, will fail in the same way.

### The default printf breaks the protocol

The host tests of the core were compiled with the ESP8266 compiler and its C library, and run on QEMU's `lx106` CPU, the
one in the ESP8266:

| C library | Result |
|---|---|
| Full newlib | All pass: 386 unit checks and 583 golden checks, against the answers of the Python version |
| Nano, the SDK default | Fails. `{"value": ld}` for integers, `lu seconds` for `uptime`, no numbers in `sysinfo`, and the float tests crash |
| Nano with `_printf_float` | Floats work, 64-bit integers still fail |

The first of these is not valid JSON. Full newlib costs 43 kB of flash (35 kB compared to nano with floats).

This also shows that the core has no unaligned access in what the tests cover, as that is an exception on this CPU.
QEMU has no ESP8266 board, so WiFi, lwIP, the servers, flash and the SDK itself were not run.

## Does it fit?

All images have WiFi (WPA3 included), lwIP, NVS, servers, console, and the modules Led, Digital and Adc. "ESP8266
limits" are those in the next section.

| Image | Size (bytes) | .data + .bss | DRAM left before any task |
|---|---|---|---|
| Default limits, nano printf (wrong answers) | 442,736 | 43,412 | 54,892 |
| Default limits, full printf | 485,776 | 43,412 | 54,892 |
| ESP8266 limits, full printf | 485,536 | 24,332 | 73,972 |
| ESP8266 limits, full printf, TLS OTA (mbedTLS 3.6.3) | **626,848** | 24,736 | 73,568 |
| ESP8266 limits, nano printf with floats | 450,416 | 24,332 | 73,972 |
| ESP8266 limits, nano printf with floats, TLS OTA | 591,472 | 24,736 | 73,568 |

`prometheus_core` is 14 kB of that and `prometheus_server` 7 kB. About 26 kB of the 48 KiB IRAM is used.

### Flash

- **4 MB**: the SDK's two-slot table has slots of 960 KiB (983,040 bytes). The TLS OTA image uses 64%. The chip maps
  1 MiB of flash at a time, so slots cannot be larger than that, whatever the size of the flash. Drivers and a web
  UI share the 350 kB that is left, but a UI can also be in the flash above the slots.
- **1 MB**: the SDK's table has slots of 448 KiB (458,752 bytes). Full printf does not link. Nano with floats fits with
  8 kB to spare, without TLS, OTA code or any driver. Even with nothing but two slots after the first 64 KiB, a
  slot is at most 491,520 bytes, and the smallest TLS OTA image is 591,472. **Two-slot TLS OTA is not possible on
  1 MB.** One slot, updated over USB, would work, but has little over MicroPython.

### RAM

Static RAM by object, in bytes:

| Object | Default | ESP8266 limits |
|---|---|---|
| `NetworkServer` | 21,268 | 7,604 |
| Device (configuration, board, command table) | 6,152 | 3,168 |
| Serial console | 3,104 | 1,888 |
| Core state | 2,488 | 1,272 |

The ESP8266 limits, as compile definitions for all components:

```
LANOT_TCP_CLIENTS=1       LANOT_HTTP_CLIENTS=2     LANOT_UDP_PEERS=1
LANOT_MAX_COMMANDS=48     LANOT_MAX_REPLY=1088     LANOT_MAX_DATAGRAM=512
LANOT_MAX_NODES=16        LANOT_MAX_MODULES=16     LANOT_MAX_BOARD_PINS=20
LANOT_MAX_CONFIG_TEXT=1024                         LANOT_MAX_CONFIG_OPTIONS=64
```

`LANOT_MAX_REPLY` follows from `LANOT_MAX_COMMANDS`, because `cap` has to fit. The console's reply buffer was 832 bytes.

Free heap with WiFi started, **estimated** from the configuration and not measured:

| | Default | ESP8266 limits |
|---|---|---|
| DRAM left after static data | 54,892 | 73,972 |
| SDK task stacks (WiFi 5120, lwIP, events, timers, idle) | -15,900 | -15,900 |
| WiFi receive buffers (16 of 524) | -8,400 | -8,400 |
| Server task stack | -8,192 | -6,144 |
| Console task stack | -6,144 | -4,096 |
| **Left** for connections, WiFi transmit and TLS | **about 16 kB** | **about 39 kB** |

WiFi keys, driver state and packets in flight come on top. The unused 22 kB of IRAM is a second heap that the SDK
can use; how much that helps was not measured.

**Measured** on a NodeMCU (ESP-12E, 4 MB) on 2026-12-25, with the image of main at that time, in bytes of data memory:

| When | Free | Lowest so far |
|---|---|---|
| Start of `app_main`, before WiFi | 64,616 | 64,616 |
| Setup network open, no client | 21,160 | 21,160 |
| Setup network open, after a scan and a phone joining | 24,968 | 20,256 |
| Joined a network, setup network still open | 20,996 | 18,876 |
| Joined, setup network closed | 23,060 | 18,876 |

So about 23 kB is free in normal use, not 39 kB, and it has been below 19 kB. The largest free block was not measured.
Closing the setup network gave back about 2 kB.

Stack never used, in bytes, at the last of those points: `lanot_server` 2,496 of 6,144, `console` 1,480 of 4,096, `net`
2,120, and of the SDK's own tasks `tiT` (lwIP) 392 and `sys_evt` 528, both of 2,048. The last two were too close and
are 2,560 now, which takes 1 kB of the free memory.

The deepest command through the core used 3.2 kB of stack in the emulator (a float over HTTP/JSON). The largest frame in
the server adds 0.7 kB, and lwIP comes below that, so 6 kB for the server task looks right but has to be checked on a
board. 8 kB is more than needed.

### With the drivers and updates

Built on 2026-12-25 with all drivers, `LocalEvents` and signed updates, **not run on a board**. Compared to the first step, all
with the web UI for the image size:

| | First step | Now, without a public key | With one |
|---|---|---|---|
| App image, of a slot of 983,040 | 537,712 | 586,032 | 602,000 |
| Static data memory | 25,060 | 25,616 | 25,640 |
| IRAM for code, of 49,152 | 26,427 | 27,579 | 27,583 |
| Heap with every device connected | | +1,460 | the same |
| Task `events`, 3,072 of stack | | +3,170 | the same |
| Free in normal use | 22,040, measured | about 16,900, expected | the same |
| Lowest | 17,212, measured | about 12,000, expected | the same |
| Free while the signature of an update is checked, servers running | | | about 5,400, expected |

Signed commands came after this table. They take 136 bytes more static memory and 6,816 bytes more of the image.
Counting disconnects and room for 16 more commands took another 260 bytes, and about 90 of the heap (computed).

The limits were set for what `nodetest.esp8266.conf` needs with everything on, and the module `Ota`: 17 sections, 52 commands,
18 modules and 826 bytes of configuration, 201 of them for the longest address of updates. A public key changes none of
these. `esp8266_limits_test` checks that it fits. The cost is in static memory:

| Limit | Before | Now | Bytes |
|---|---|---|---|
| `LANOT_MAX_KEY`, new. The longest key is 3 characters | 16 | 8 | -384 |
| `LANOT_MAX_CONFIG_TEXT`. The comments are left out of the image | 1,024 | 896, later 864 | -128 |
| `LANOT_MAX_CONFIG_OPTIONS` | 64 | 48 | -64 |
| `LANOT_MAX_NODES`, `LANOT_MAX_MODULES`, with the check for pins used twice | 16, 16 | 18, 20 | about +250 |
| `LANOT_MAX_COMMANDS`, `LANOT_MAX_REPLY` | 48, 1,088 | 64, 1,088 | +256, 16 for each command |

`cap` has 169 bytes with everything on, and up to 512 with a full command table. TLS, with 17 kB in one
piece plus the handshake, would not fit next to the drivers.

## TLS for OTA

**Decided on 2026-12-25: no TLS on this chip. Updates are signed images over plain HTTP.** With 22 kB free in normal use and
29 kB with the servers stopped, as measured above, the 17 kB in one piece and the handshake are too tight. How it works and what it
protects against is in the [README of the project](../src/firmware/esp8266/README.md#updates-over-the-network). The rest
of this section is what was found before that.

- TLS 1.2 with ECDHE and AES-GCM builds and links with mbedTLS 3.6.3.
- A TLS record can be 16 kB, and servers like GitHub's decide the size. With `MBEDTLS_DYNAMIC_BUFFER` the buffers only
  exist while they are needed. It still takes about 17 kB in one piece, plus the handshake. That should fit in 39 kB
  if the servers are stopped or idle during OTA, but was not run. It does not fit with the default limits.
- TLS 1.3 is not realistic: in this SDK it cannot be combined with dynamic buffers, so 20 kB would be taken for the
  whole connection. Post-quantum key exchange is out for the same reason.
- **The certificate bundle is turned off for ESP8266 in the SDK**, and `esp_https_ota` there has no field for it. OTA
  has to pin one or a few root certificates in the image. If the server changes to another root, devices with
  only the old one can no longer update over the air. A hub with a stable root avoids that.
- There is no hardware for AES or SHA of the kind ESP32 has. Expect a handshake of seconds.

## Signed OTA

Found while building it, 2026-12-25. None of it has run on a chip.

- **`esp_ota_get_partition_description()` does not work for ESP8266.** It reads the description at the start of the image, where
  ESP32 has it. Here it is at the start of the constants, some 430 kB into the image. The trailer therefore has the name,
  version and board of its own.
- **`app_elf_sha256` in that description is always zero**, because the SDK does not have esptool fill it in. Two images
  cannot be told apart by it.
- **The bootloader starts the other slot by itself** when the chosen one is damaged, and only looks at a checksum of one
  byte. A refused image has to be made unbootable, not just left alone.
- `esp_ota_begin()` erases everything at once. Sector by sector, as the data comes, needs no `esp_ota_*` call but
  `esp_ota_set_boot_partition()`.
- The CPU has no atomic read-modify-write instructions, and the SDK no replacement: `std::atomic` works for loading and
  storing, and `exchange()` or `++` do not link.
- mbedTLS 2.16 has all that ECDSA needs, and it was in the image already for WPA3. Checking a signature takes 1.9 kB of
  stack and 4.6 kB of heap, and the whole update 3.5 kB of stack, measured on the emulated CPU with the settings of the
  firmware. Nothing that came into the image with this uses `pthread_once()`; the cross reference in the link map lists no
  user of it.

## What the port consists of

Sizes: S is up to a day or two, M about a week, L several weeks.

| Piece | Size | Main risk |
|---|---|---|
| Build image, project files, CI job | S | Old Python packages the SDK requires; toolchain is a single download from Espressif |
| Platform, Hal and console | S | Small. A first version was written for this check: 110 lines for Platform and Hal, and the ESP-IDF console with other includes and driver names. GPIO 6-11 are the flash, GPIO 0, 2 and 15 decide the boot mode |
| Network layer | M | `net_machine` and `net_text` have no platform code. `net_idf.cpp` (525 lines) uses ESP-IDF 6 calls: `esp_netif` objects do not exist, events and `esp_wifi` are close. AP and station at the same time cost RAM |
| Partitions and OTA | M | No rollback in the bootloader. Needs our own boot counter, which only helps if the image gets as far as `app_main`. The table is final from the first flash |
| TLS for OTA | M | RAM, and pinned certificates; see above |
| Bus layer: I2C, onewire, DHT, NeoPixel | M | Written, not run on a chip. All in software; how each deals with interrupts is in `src/firmware/esp8266/README.md` |
| Memory work and long-run tests on boards | M | Only shows on hardware: heap fragmentation, watchdog, many clients |

Added up, that is a rough four to six weeks, most of it in things that need a board. Moving a board from MicroPython needs
one flash over USB.

Impossible, or not worth it: loading modules, flash encryption, secure boot, TLS 1.3 and post-quantum key exchange,
HTTPS on the device, two-slot OTA on 1 MB. The `Adc` module has one input with 10 bits.

## What to do in the shared code now

Done here, because the build needed it: the two changes in the table above. Checked with the host tests, the `gcc8`
target, and ESP-IDF 6.1.1 builds of `nodetest` for `esp32` and `esp32c6`.

Worth doing in the work that is going on anyway:

1. **Make the console's reply buffer a limit.** It is a fixed 2048 bytes in `prometheus_platform_idf`. It should
   follow `LANOT_MAX_REPLY` or have its own definition.
2. **Keep the OTA logic apart from the ESP-IDF calls**, as in `prometheus_net`. Confirming an image, rollback and the
   choice of trusted roots are what will differ.
3. **Do not assume the certificate bundle or bootloader rollback** in shared OTA code.
4. **Keep limits as compile definitions** in new components, drivers included. The SSD1306 frame buffer alone is
   1 kB.
5. **The ADC range is decided: 0 to 4095**, as the Hal promises on every chip. The ESP8266 has 10 bits, so the value moves in
   steps of about 4 without extra resolution. The input range is 0 to 1.0 V on the bare module, and 0 to about 3.2 V on
   NodeMCU and D1 mini boards, which have a divider. The MicroPython version answers 0 to 1024, and clients that read the
   ADC see the difference.

Not needed: replacing `printf` in the core. Full newlib fits on 4 MB, and 1 MB is out for other reasons.

## How this was checked

The builds were not in the repo. The SDK image is now in `tools/build-ports/esp8266-rtos`, the project in
`src/firmware/esp8266`, and the emulator tests in `src/firmware/test/lx106`. What was used for this check: SDK image, with the toolchain address and checksum from the SDK's `tools/tools.json`:

```dockerfile
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl git make cmake ninja-build \
      gperf flex bison python3 python3-venv binutils file
ENV IDF_PATH=/opt/sdk/rtos-sdk
RUN git init -q "$IDF_PATH" && cd "$IDF_PATH" \
 && git remote add origin https://github.com/espressif/ESP8266_RTOS_SDK.git \
 && git fetch -q --depth 1 origin 57350732cb9f4db41d29352a614c21d58e357f3d && git checkout -q FETCH_HEAD \
 && git submodule update --init --depth 1 components/lwip/lwip components/json/cJSON components/mqtt/esp-mqtt \
      components/mbedtls/mbedtls_v2/mbedtls components/mbedtls/mbedtls_v3/mbedtls
RUN curl -fsSL -o /tmp/t.tgz https://dl.espressif.com/dl/xtensa-lx106-elf-gcc8_4_0-esp-2020r3-linux-amd64.tar.gz \
 && echo "0a1804b5e2231c6db8b72af6bc2a0f9a5b6994cfba29956d412651109f13fe7e  /tmp/t.tgz" | sha256sum -c - \
 && tar -xzf /tmp/t.tgz -C /opt/sdk
RUN python3 -m venv /opt/sdk/py && /opt/sdk/py/bin/pip install 'setuptools<70' wheel \
 && /opt/sdk/py/bin/pip install -r "$IDF_PATH/requirements.txt"
ENV PATH=/opt/sdk/py/bin:/opt/sdk/xtensa-lx106-elf/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
```

The project's `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.5)
set(COMPONENTS main esptool_py partition_table bootloader pthread)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17" APPEND)
idf_build_set_property(C_COMPILE_OPTIONS "-std=gnu11" APPEND)
# plus the limits above, through COMPILE_DEFINITIONS
project(lanot_esp8266)
target_link_libraries(${CMAKE_PROJECT_NAME}.elf "-u pthread_cond_init")
```

`sdkconfig.defaults`, with the last four lines only for the OTA image:

```
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_TWO_OTA=y
CONFIG_COMPILER_OPTIMIZATION_LEVEL_RELEASE=y
# CONFIG_NEWLIB_NANO_FORMAT is not set
CONFIG_MBEDTLS_V3=y
CONFIG_MBEDTLS_TLS_CLIENT_ONLY=y
CONFIG_MBEDTLS_DYNAMIC_BUFFER=y
CONFIG_MBEDTLS_DYNAMIC_FREE_CONFIG_DATA=y
```

Built and measured in the image with:

```sh
cmake -G Ninja -DPYTHON_DEPS_CHECKED=1 -DSDKCONFIG_DEFAULTS=sdkconfig.defaults .. && ninja
python3 $IDF_PATH/tools/idf_size.py lanot_esp8266.map
```

The host tests ran on Debian's QEMU 7.2 (`qemu-system-misc`), linked without the SDK against the toolchain's `libc` or
`libc_nano`, with a small startup file, semihosting for files and output, and exception vectors that end the run with
an error:

```sh
qemu-system-xtensa -M sim -cpu lx106 -m 8M -nographic -monitor none -semihosting -kernel <test>
```

## Not checked

- Anything on hardware: boot, WiFi, free heap, throughput, stability.
- The servers on ESP8266's lwIP. They compile and link; their tests only ran on Linux.
- A TLS connection. No longer needed, see above.
- An update over the network: the download, writing to flash, changing slots, and going back.
- Task stack sizes on the device, and how much the IRAM heap helps.
- Drivers and their timing with WiFi on. The buses are tested against simulated wires, with interrupts at bad moments, and the
  timing of the code itself was only counted in the disassembly.
- Which of the boards in use have 1 MB of flash. That decides how many can move at all.
