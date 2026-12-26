# C/C++ firmware plan

Status: track A and phases 1 to 5 are done, and `nodetest` runs the core, WiFi
and the servers. Bug fixes to the MicroPython framework are in review (#34 and
#35). Next: the first flash of a NodeMCU-32S, see `src/firmware/README.md`, then
phase 6. Nothing has run on real hardware yet. Last
updated 2026-12-24.

This document records the plan for a C/C++ version of the `prometheus`
MicroPython framework in `src/core/prometheus`, and the decisions taken while
planning it. The MicroPython version stays in place and keeps working until the
C/C++ version is at the same level.

## Goals

- A C/C++ firmware for ESP32-family chips that speaks the same protocol as
  today's `prometheus`, so the existing clients (`deploy/clients`, `html5ui`,
  `test/clients`) keep working unchanged.
- One firmware image per chip target, with the device described by
  configuration instead of per-device code.
- A module interface with a versioned C ABI, so modules can be built in now and
  loaded at runtime later.
- Keep the door open for ESP8266 as a later, separate branch of work.

## Decisions

| Topic | Decision |
|---|---|
| Framework | ESP-IDF, ESP32 family only. ESP-IDF v6.1.1 for the new firmware. |
| Location | New folder in this repo, `src/firmware/`. MicroPython code is left untouched. |
| Protocol | Compatible with today's commands and URLs, minus the unsafe admin commands. |
| First scope | Core framework plus the `nodetest` device. Other devices follow. |
| Chip tiers | ESP32-C6 for battery-powered nodes. ESP32-S31 for mains-powered nodes (display, console, module loading). Classic ESP32 (NodeMCU-32S) as a development target for the boards already on hand; no new purchases of it. |
| Module loading | Built-in modules everywhere. Runtime loading on classic ESP32 and ESP32-S31. ESP32-C6 gets built-in modules and full OTA only, because loading there requires turning off the PMP IDRAM split. Its partition table has no module partition; the OTA slots share the space. |
| ESP8266 | A C/C++ port for boards with 4 MB flash has started as a separate track (D); boards with 1 MB stay on MicroPython. See the [findings](esp8266-port-findings.md). |
| ADC range | 0 to 4095 on every chip. ESP8266 measures 10 bits, which are scaled up: steps of about 4, no extra resolution. MicroPython answers 0 to 1024 there, so clients see larger values after a board is moved over. |
| MicroPython | The fork is updated to v1.29.0 and its build image to ESP-IDF v5.5.2 (the version that release recommends). It keeps its own build image; released MicroPython does not support ESP-IDF 6 yet. |
| TLS | OTA and module downloads go over TLS, except on ESP8266, see the next row. HTTP/JSON, UDP and TCP stay plaintext for now. |
| OTA on ESP8266 | A signed image over plain HTTP, without TLS (2026-12-25). 22 kB of memory is free in normal use and 29 kB with the servers stopped, measured on a NodeMCU, and TLS needs 17 kB in one piece plus the handshake. The firmware is not secret; what matters is that a device never runs an image that the owner did not sign. An image without a public key has no OTA. Nothing changes for the other chips. |
| Board in an update | A device refuses an image that was built for another board profile, on every chip (2026-12-25). On ESP8266 the board is in the signed trailer, elsewhere in a record in the image. |
| Updates of battery nodes | The node asks at its heartbeat, and the bridge answers with an HMAC over the node's nonce (2026-12-25). The image comes over WiFi and TLS as on the always-on nodes, signed. It is kept when the bridge has answered the new image. The bridge that answers is a module of the C++ firmware, [prometheus_bridge](../src/firmware/components/prometheus_bridge/README.md). See [battery-node.md](battery-node.md#updating-a-node-that-sleeps). |
| Post-quantum | Hybrid key exchange (`X25519MLKEM768`) via Espressif's `esp-pqc` behind a build switch. Long-term goal, not required from day one. `esp-pqc` 0.1.0 is marked experimental, replaces ESP-IDF's mbedTLS, and does not list ESP32-S31, so this waits. |
| Command authentication | Long-term goal: per-device shared key, HMAC over command plus a monotonic counter (HOTP-like, replay-safe). Not required from day one. Done in the firmware, see [command-authentication.md](command-authentication.md). |
| Hardware security | Flash encryption, secure boot and related features go in a separate release profile, later. They are irreversible, so they stay off on prototype boards. |
| PCB and hardware | Separate track. Prototyping happens on breadboard first and does not block firmware work. |

## The three layers

1. **Core**: network stack, events, protocol servers, buffers, command
   registry. Shipped as firmware, updated by OTA.
2. **Modules**: device drivers and experimental protocol modules (for example
   SSL or IRC bridges onto the command registry). Statically linked and
   self-registering through a module descriptor. Later also loadable.
3. **Device configuration**: which pins and services are enabled on this
   device. Data in NVS or a JSON file, not code. Survives OTA.

Module descriptor (plain C, no C++ types across the boundary):

```c
typedef struct {
    const char *name;
    uint32_t version;
    uint32_t abi_version;
    esp_err_t (*probe)(const lanot_config_t *cfg, lanot_node_t *parent);
    void (*remove)(lanot_node_t *node);
    const lanot_command_t *commands;
} lanot_module_t;
```

Modules call the core only through one defined set of exported C functions.
That set is the ABI.

## Layout

```
src/firmware/
  components/
    prometheus_core/     node tree, command registry, frame parser (no ESP-IDF dependencies)
    prometheus_platform_idf/  clock, reset, lock, GPIO, ADC and serial console on ESP-IDF
    prometheus_net/      WiFi STA/AP, provisioning, NVS configuration
    prometheus_server/   UDP 9195, TCP 9195, HTTP/JSON 8080
    prometheus_drivers/  one file per driver, written against a small bus interface
    prometheus_local_events/  sensor values on the display
    prometheus_battery/  sensor nodes that sleep: state machines, ESP-NOW to the bridge, deep sleep
    prometheus_bridge/   receives from those nodes, and answers when they ask for an update
    prometheus_ota/      OTA over TLS, image format with signatures, keeping or giving up a new image
  boards/                board profiles (logical pin names to GPIOs)
  devices/nodetest/      main/, sdkconfig.defaults, partitions.csv; ESP32-C6 has its own table
  devices/bridge/        nodetest with prometheus_bridge
  devices/room-sensor/   the battery node for ESP32-C6, see battery-node.md
  test/                  host tests of the core, the servers and the configuration files
```

## Rules that keep ESP8266 cheap to add later

- The core has no platform dependencies and is testable on Linux.
- UDP and TCP servers are written against BSD sockets.
- Drivers are written against our own bus interface (I2C, SPI, onewire, GPIO,
  ADC), not directly against ESP-IDF.
- Shared code stays within C11 and C++17, and compiles with GCC 8.
- Buffer sizes and client counts are compile definitions, because ESP8266 needs smaller ones.
- Shared OTA code does not assume bootloader rollback or a certificate bundle. ESP8266 has neither.

## Tracks

| Track | Content | Depends on |
|---|---|---|
| A. MicroPython maintenance | Fork to v1.29.0, build image on ESP-IDF v5.5.2, ESP8266 build included | Nothing |
| B. C/C++ firmware | Phases 1 to 8 | Nothing |
| C. Module loading | Phase 9 | Track B |
| D. ESP8266 in C/C++ | Platform, network and OTA layers on ESP8266_RTOS_SDK, 4 MB boards only | Track B, and a memory test on a real board |
| E. PCB and hardware | Function connector, adapter boards, board profiles | Breadboard experience from B |
| F. Local console | Phase 10 | Track B, display hardware |
| G. Web UI and hub | Shared UI build, hub container, USB page | Track B phase 4 |

Tracks A and B can run in parallel. Track A is worth doing first or alongside,
because the ESP8266 boards are what is actually in use and an up-to-date
MicroPython device is the reference the C/C++ version is compared against.

### Track A notes

- The fork was upstream v1.27.0 plus six commits (custom boards, the SPIRAM
  variant, the C6 board, network init in `inisetup.py`). All six apply to
  v1.29.0 without conflicts, on the fork branch `microwsh-1.29`.
- `tools/mods/` is an unused copy from 2018 and does not need carrying
  forward. Whether to delete it, and the old `tools/*_mpconfigport.h` and
  `tools/*inisetup.py` copies, is open.
- The manifests under `tools/` were unused and are removed; the real ones live
  in the fork's board folders.
- `ESP32_MICROWSH_C6` has only 4% of its app partition free with MicroPython
  1.29.
- With ESP-IDF 5.5.2, MicroPython 1.29 uses the new ESP-IDF I2C driver. `scan`
  and `rescan` need a check on a real ESP32 board.

### Track D notes

Checked on 2026-12-24 with a real build, see [esp8266-port-findings.md](esp8266-port-findings.md):

- Core and servers build for ESP8266 with two small changes. With WiFi and TLS OTA the image is 612 KiB.
- Two-slot OTA over TLS fits on 4 MB flash and does not fit on 1 MB.
- RAM is the limit. The default buffer sizes leave too little for TLS, so ESP8266 gets its own.
- The SDK's default `printf` gives wrong answers, so `CONFIG_NEWLIB_NANO_FORMAT` has to be off.
- First step: `nodetest` with WiFi, servers and console in [`src/firmware/esp8266`](../src/firmware/esp8266/README.md). It
  has only been built. Part 6 of the [hardware test plan](hardware-test-plan.md) measures free heap on a board.
- Measured on a board on 2026-12-25: 22 kB free in normal use, 29 kB with the servers stopped. Too tight for TLS, so OTA is a
  signed image over plain HTTP, with a rollback of its own. Built and tested in an emulator, not yet on a chip.
- Next: that on a board, and the buses and drivers. The README of the project lists what each needs.

## Track B phases

**1. Skeleton and build**
- New build image for ESP-IDF v6.1.1, published next to the 5.5.x image.
- ESP-IDF project with CI targets `esp32`, `esp32c6` and `esp32s31`.
- Partition table with two OTA slots, NVS, and a module/data partition. The
  module partition is reserved from the first build because the partition table
  cannot be changed safely over OTA. ESP32-C6 has a table without it.
- Confirmed: `esp32s31` is a full target in v6.1.1. `elf_loader` 2.1.0
  declares all three targets and this ESP-IDF version (not compiled yet).
  `esp-pqc` does not list ESP32-S31.

**2. Core**
- `Node` with `register(prefix, name, child)`, producing the same command keys
  (prefix + data value) and the same URLs (`api/<path>/<method>`) as today.
- Decided: HTTP arguments are percent-decoded, which the MicroPython version
  does not do. Frames over UDP and TCP stay as they are.
- Static command tables per class instead of decorators and a startup remap.
- Port of the `Buffer` frame parser (`\n` split, `\r` end, `key=value&...`
  arguments) with fixed buffer sizes.
- Module descriptor and the exported core C interface.
- Configuration layer and board profiles. Implemented as INI-like text
  (`[Led blue_led]`, `pin = led0`) so the core needs no JSON parser.
- Command replies go to a generic text sink, not directly to a socket.
- Host tests comparing the command table and `schema` output against the
  Python version for the same node. This is the compatibility proof.

**3. Network and provisioning**
- STA with fallback to AP, as in `pnetwork.py`, but event-driven.
- SSID and password stored in NVS instead of `sta_if.cfg`.
- AP password generated randomly at first boot and stored in NVS, shown on the
  display, the serial console or a label. Not derived from the MAC address:
  the firmware is published openly, so anything derivable from it is known.
  The display is done for `nodetest`, on by default (`setup` under
  `[LocalEvents events]`), and not tried on hardware.
- AP/setup mode only opens at first boot or on a button press, and closes
  itself after a few minutes.
- `connect ssid:password` kept, but only in AP mode. The serial console is the
  exception: whoever is at the device can set and forget the network at any time.

**4. Servers**
- UDP and TCP on 9195 with `cap`, `uname`, `version`, `sysinfo`, `uptime` and
  all registered commands.
- HTTP on 8080: `schema`, `schemauri`, `favicon.ico`, `callback=` (JSONP), same
  content type and CORS header.
- Console over USB serial using ESP-IDF's console component.
- Several simultaneous clients. All servers share one FreeRTOS task, since
  commands run one at a time anyway.

**5. Security and OTA (day one)**
- Removed: `eval`, `shell`, `tftpd`, and the file commands over the network.
- `reset` and `die` work as today, behind a switch like today's
  `reset_enabled`.
- OTA fetches firmware over TLS from a URL stored in the device configuration.
  On ESP8266 it is a signed image over plain HTTP instead, see the decisions.
  An OTA command can only make the device fetch from that source.
- A new image is confirmed when it is on the network. The exceptions, for a
  device without credentials or with its access point off, are in
  `components/prometheus_ota/README.md`.
- Flashing over USB works as a fallback in the development profile. It does
  not once flash encryption is enabled; see the release profile below.
- No shared secrets in the firmware image. Release binaries are public.
- Build hardening on: stack protection and watchdogs.
- Limits on attempts and connections per client.
- The device API today answers with `Access-Control-Allow-Origin: *`, supports
  JSONP, and uses GET for state-changing commands, so any web page open in a
  browser on the LAN can drive devices. Kept at first for compatibility;
  tightened once the hub proxies calls (see track G).
- The signature format for OTA images and modules has an algorithm field from
  the start, so signing can be turned on or changed later without a new format.
- Done. The server is checked against the ESP-IDF certificate bundle, signing
  is implemented and off, and no command accepts a URL. Details, limits and the
  commands for the owner are in `components/prometheus_ota/README.md` and
  `FORMAT.md`. None of the removed commands exist in the C/C++ code, and a host
  test checks that they get no answer.

**6. Drivers for nodetest**
- Built in: `Led`, `Digital`, `Adc`.
- I2C with auto-detection and `rescan`: SSD1306 (0x3c), DS1307 (0x68), AT24C32
  (0x57), CCS811 (0x5a), ADS1115 (0x48), Nano (0x08), BMP280 (0x76), HDC1080
  (0x40).
- Onewire DS18x20, DHT11/22, NeoPixel, MAX7219.
- Order: SSD1306, DHT and DS18x20 first, the rest as hardware is wired up.
- Status: written and tested on fake devices, not on hardware. AT24C32 (the
  4 kB EEPROM on the clock modules) is left out on purpose until something
  needs it: the MicroPython version has no commands for it. The answers are
  compared with the Python drivers, except for BMP280.

**7. The nodetest device**
- `LocalEvents` ported as its own task that refreshes the display.
- Verified against `test/clients/nodetest.py` and `html5ui` with no client
  changes.
- Status: done on simulated devices, not on hardware. `LocalEvents` is in
  `components/prometheus_local_events`. The clients run unchanged against the
  real servers in `src/firmware/test/client_test.py` and `html5ui_test.py`.
- That showed what the generated Python clients could not read from either
  version: answers over 10 bytes on TCP, a DS18x20 on UDP, which takes longer
  than they waited, and `cap` over 100 bytes. The clients now read whole
  answers. Copies made before that, such as those in
  `src/devices/esp32-test01`, still have those limits.

**8. Release**
- `release.yml` builds and publishes the C/C++ firmware next to the
  MicroPython binaries.
- New workflow steps follow the existing convention: actions pinned by full
  SHA with a version comment.

## Later phases

**9. Module loading (track C)**
- Espressif `elf_loader` (v2.1.0 at the time of writing), shared objects via
  `dlopen`/`dlclose`, symbols exported with `esp_elf_register_symbol()`.
- Starts with an experiment on classic ESP32: build one driver (for example
  SSD1306) as a `.so`, measure free internal RAM before and after loading with
  WiFi and servers up, confirm `dlclose` returns the memory. Then ESP32-S31,
  loading from PSRAM.
- Module store on the module partition, signature and ABI-version check before
  activation, rollback to a safe mode without loaded modules after repeated
  boot crashes, and a `modules` command showing name, version and hash.
- A loaded module with the same name and a higher version overrides the
  built-in one ("light OTA").
- `elf_loader` has no signature verification; that is ours to add.
- WASM (WAMR) is a fallback only if isolation of experimental code becomes a
  real need.

**10. Local console (track F, S31 tier)**
- Terminal on an SPI colour display, Bluetooth HID keyboard. The keyboard is
  paired with secure pairing, because the local console has extended rights.
- Remote commands to other nodes from the console (`@sensor01 d`), building on
  the chain/proxy client idea.
- `ls`, `cat`, `rm` against the module/data partition from the local console.
- Possible REPL as a loadable module (embedded MicroPython or another small
  interpreter). Not investigated yet.

**Security, long term**
- Signed commands with a per-device shared key and counter: done, see
  [command-authentication.md](command-authentication.md).
- Signed OTA images and modules.
- Post-quantum hybrid key exchange, HTTPS on the device, and a small private
  certificate authority.

**Release profile (later, hardware security)**

A separate build profile for devices that leave the bench. Not used on
breadboard prototypes.

| Feature | What it gives |
|---|---|
| Flash encryption | WiFi credentials and keys cannot be read out of a device someone takes. Matters most for devices placed outdoors. |
| Secure boot | Only firmware signed with our key starts. |
| Anti-rollback | An old, vulnerable firmware cannot be put back. Builds on secure boot. |
| Hardware-held keys | The device key can be used for signing but never read out, not even by the firmware. On newer chips, not classic ESP32. Fits the signed commands above. |
| JTAG and download mode disabled | Closes the debug ports. |
| Memory protection | Data cannot run as code. This is what ESP32-C6 keeps by not loading modules. |
| WPA3 | Better protection of the WiFi link itself. Needs support in the access point. |

Caveats:
- Flash encryption and secure boot are burned into the chip and cannot be
  turned off.
- With flash encryption in release mode, plain flashing over USB only works on
  new, untouched boards. After that OTA is the only way in, so OTA rollback
  becomes critical.
- If the secure boot signing key is lost, the device can never be updated.
- None of this exists on ESP8266, where credentials sit readable in flash. Neither does OTA rollback in the
  bootloader; the image does that itself. ESP8266 refuses older versions over the network, but not over USB.

## Track E: PCB and hardware

- Design the main board around a fixed connector defined by function (I2C,
  onewire, SPI, ADC, NeoPixel, DHT, 3.3 V, ground), not around one chip.
- A small adapter board per chip module maps its pins to that connector:
  ESP32-S31, ESP32-C6, NodeMCU ESP32, and possibly ESP8266.
- The firmware has one board profile per adapter. Breadboard prototyping
  doubles as the test of each profile.
- To account for: ESP8266 has one ADC input and few pins, so optional signals
  should be grouped; classic ESP32 has input-only pins, strapping pins and ADC
  channels that do not work with WiFi on; the antenna needs clearance, so the
  adapter should overhang the board edge; battery and mains tiers have
  different power needs.
- The mains-tier board should have an SPI display connector and possibly an SD
  card slot.

## Track G: web UI and hub

Design principle: devices stay standalone. One device and a network stack is
enough. Anything central is built on top and is optional.

**One UI build, two ways to run it**
- On the device: static files, gzipped into the firmware and served by the
  HTTP server. The device list is just the device itself. Done: the firmware
  build takes the page as a file that `src/ui/Dockerfile` has built, and CI
  stops without it.
- Central hub: the same files in a container, plus a small backend that
  discovers devices, proxies calls to them and holds the firmware catalogue.
- The UI is rendered client-side from the device schema, with a small library
  (not React, not HTMX: HTMX would need the HTML rendered both in C on the
  device and again in the hub). Decided.
- Styling with Tailwind. It is a build-time tool; the output is a plain CSS
  file with only the classes in use. Class names must appear as whole strings
  in the source, so dynamic controls use a fixed class-to-style table. The
  build runs in a container and in CI.

**Hub backend**
- Go, standard library only, on the same distroless non-root base as
  `wshno/static-server`.
- Decided: reuse `wshno/static-server` for the file serving (path safety,
  header and cache rules, SPA fallback, health check, graceful shutdown). It is
  `package main` today and only allows GET and HEAD, so it is first split into
  an importable handler package plus its command, as a separate PR in that
  repo when the hub work starts. Its image and behaviour for existing users
  must not change. The hub is then a separate binary that mounts that handler
  at `/` and adds its own routes for the device proxy, discovery, firmware
  catalogue and metrics.
- Not doing: adding proxying to static-server itself, since hub targets are
  discovered at runtime and that would stretch its scope.
- Sources live in this repo: `src/ui/` and `src/hub/`. The hub can move to its
  own repo later if it grows.
- 2026-12-25: the hub can be deployed to Kubernetes, see `src/hub/deploy/README.md`. It is released on its own with
  tags `hub-v<version>`, while `v<version>` stays the firmware's. Not deployed yet.

**Extended schema**
- The existing `schema` stays unchanged for current clients.
- A new schema endpoint adds, per method: read/write/action, value type, unit
  and arguments.
- The UI has dedicated controls for known classes and a generic fallback, so
  new modules show up without UI changes.

**Discovery (hub)**
- Done: manual add in the configuration, and a scan of given address ranges, off
  by default, where each device waits for approval. The page of the hub shows
  what it found, with "Add" and "Forget". See `src/hub/README.md`. Not tried
  with real devices.
- Not done: optional self-registration from the device (hub address in device
  configuration), and broadcast/mDNS when the hub runs with host networking.
  The scan covers the same devices and also works from a container.
- mDNS on the device regardless. Not done.

**OTA from the hub**
- The hub reads releases from the GitHub repo, compares with each device's
  `version` and `uname`, and tells the device to fetch the right image.
- The device fetches over TLS from GitHub or from a hub with a publicly issued
  certificate, using the ESP-IDF certificate bundle. No private CA needed.
- Not built. `src/hub/README.md` has a proposal, with what differs for ESP8266
  and what it needs from command authentication. To be decided.

**USB page (no hub needed)**
- Flash over USB from the browser with Web Serial, WiFi setup over USB, a
  browser console against the USB serial console, and file view of the data
  partition.
- Can be a static page on GitHub Pages for this repo.
- A page served over HTTPS cannot call devices over plain HTTP, so that page
  only does the USB functions and the hub proxies device calls itself.

**Standalone on a new network**
- In AP mode the device serves the same UI with a WiFi setup page. Done, see
  `src/ui/README.md`. A captive portal, which would open the page by itself, is
  not; the same file says what it takes.

**History**
- The hub can poll devices and expose the values as metrics for an existing
  monitoring system, instead of building storage and graphs.

**Container**
- Rootless, read-only filesystem, runs on Docker or Kubernetes.

**Security**
- Network separation with the hub as the only door: devices sit on their own
  IoT network that only the hub reaches, and login happens in front of the
  hub. Plaintext and missing authentication on the devices then matter much
  less, and the devices need no change.
- Once the hub proxies device calls, the browser no longer needs direct
  access, so CORS and JSONP on the devices can be restricted or switched off
  by configuration. The page that a device serves itself has never needed
  either; html5ui is the only thing left that does.
- Releases are signed and published with checksums, so the hub and the USB
  page can verify a file before flashing it.

Steps:
1. Extended schema (part of phase 4).
2. Shared UI build, embedded in the firmware, with WiFi setup in AP mode. Done,
   not tried on hardware.
3. Hub container: discovery, proxy, firmware catalogue, OTA button.
4. USB page: flashing, WiFi setup, console.

Open: whether the browser flashing tools support ESP32-S31 yet.

## Explicitly left out of the first round

- `crypto.py` (home-made RSA) and `sslsocket.py`; mbedTLS replaces them when
  needed.
- `nodedata.py`, `irc.py`, `console.py`; not used by nodetest.
- Other devices (greenhouse, rover, test01 to test03).
- Thread/Zigbee transport. Servers are built so a new transport can be added as
  a module.

## Open items

- How a node that sleeps gets its configuration and its updates: the proposal is in [battery-node.md](battery-node.md).
- Whether the device should also listen on port 80, so that its address can be
  typed without `:8080`.
- Whether WiFi credentials should move from the address of a GET to the body of
  a POST. It keeps them out of logs, and other web sites could then be refused;
  it does not encrypt them.
- Where devices fetch updates from: `url` in `nodetest.conf` is not set yet.
- When to start signing releases, and with which key. ESP8266 has no updates over the network before that.
- Pin map for the first breadboard setup (needed in phase 6).
- Partition sizes proposed in #36: two 1536 KiB OTA slots, 896 KiB modules
  (LittleFS), 48 KiB NVS, partition table at `0x10000`. ESP32-C6 has two
  1984 KiB OTA slots and no modules partition. To be confirmed
  before the first device is flashed, since the table cannot change over OTA.
- The `nodetest` board profiles for ESP32-C6 and ESP32-S31 are placeholders. On
  ESP32-S31 the ADC input range ends at 2 V, not 3.3 V, which the PCB track has
  to account for.
- Quirks kept for compatibility, to decide: `Led.value` only treats `true` as
  on, schema keys drop every `root.`.
- `sslsocket.py`, `crypto.py` and `irc.py` in the MicroPython framework are
  broken and need rework or removal.
- Hardcoded credentials in the example devices and test sketches should be
  removed from the repo and rotated.
- Which of the ESP8266 boards in use have 1 MB of flash; those cannot move to the C/C++ firmware.
- Memory cost of `esp-pqc` on ESP32-C6, and ESP32-S31 support in it.
- Which of the hardware security features ESP32-S31 has; not checked yet.
- Whether Ethernet on ESP32-S31 is available (sources disagree); check the
  datasheet.
- Price and availability of ESP32-S31 modules.

## Things verified during planning, and things that were not

Verified on 2026-12-24:
- ESP-IDF v6.1.1 (2026-11-16) is the latest stable 6.x release.
- MicroPython v1.29.0 (2026-08-24) recommends ESP-IDF v5.5.2; ESP-IDF v6.1
  support exists only on its `master` branch.
- `elf_loader` lists ESP32, ESP32-C6 and ESP32-S31 as supported, with PSRAM
  execution on S31 but not on classic ESP32 or C6.
- The firmware skeleton builds for `esp32`, `esp32c6` and `esp32s31` in the
  ESP-IDF 6.1.1 image, and the `esp32` build boots in QEMU.
- The core produces the same command table and `schema` output as the Python
  framework for three node trees (host tests), and builds as an ESP-IDF
  component for `esp32` and `esp32c6`.
- `nodetest` with WiFi, the servers, the drivers and OTA builds for all three
  chips and uses 64% (`esp32`), 70% (`esp32s31`) and 58% (`esp32c6`, which has
  larger slots) of an OTA slot. In QEMU, an `esp32` image updates itself over HTTPS, refuses images it
  should not install, and survives a power cut during the download. With
  a stand-in for the WiFi driver, the servers answer over lwIP and the
  bootloader rolls back an image that was not confirmed.
- In the same QEMU setup, with fake devices, `LocalEvents` updates the display
  while the servers answer.
- MicroPython 1.29.0 builds for all boards with ESP-IDF 5.5.2; the ESP32
  build boots in QEMU as far as the radio init.
- The core and servers build into an ESP8266 image with ESP8266_RTOS_SDK, and the core passes its host tests on an
  emulated ESP8266 CPU.

Not verified:
- Anything on real hardware.
- Deep sleep, waking up, ESP-NOW and the current draw of [battery nodes](battery-node.md). No emulator has them.
- An update over the network on ESP8266.
- Memory figures for WAMR, `esp-pqc` and loaded modules on our targets.
