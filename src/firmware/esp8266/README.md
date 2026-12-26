# nodetest on ESP8266

An image with WiFi, the servers and the same drivers as on the other chips. For boards with 4 MB of flash. The first step, all
but the buses and drivers, has run on one NodeMCU: it boots, opens the setup network, scans, serves the page and joins a
network. The numbers from that are in the findings. **No bus and no driver has run on this chip yet.** What
to check is in part 6 of the [hardware test plan](../../../docs/hardware-test-plan.md), and why it looks like
this in the [findings](../../../docs/esp8266-port-findings.md).

It is a project of its own because it builds with ESP8266_RTOS_SDK. ESP-IDF 6 would also pick up an ESP8266 component in
`components/` and fail on it. What is shared comes from there:

| Part | From |
|---|---|
| Core, servers, drivers, `LocalEvents` | `../components/prometheus_core`, `prometheus_server`, `prometheus_drivers` and `prometheus_local_events`, unchanged, with the smaller limits in `CMakeLists.txt` |
| Network | `../components/prometheus_net`, with `net_esp8266.cpp` in place of `net_idf.cpp` |
| Console, `stats` | `console.cpp` and `stats.cpp` in `../components/prometheus_platform_idf` |
| Platform and Hal | `components/prometheus_platform_esp8266` |
| Updates | `../components/prometheus_ota`, with `update_esp8266.cpp` in place of `update_idf.cpp` and `confirm.cpp` |
| Configuration | `../devices/nodetest/nodetest.esp8266.conf` and a profile in `../boards` |

## Building

From the root of the repository:

```sh
docker run --rm -v "$PWD:/lanot" -w /lanot/src/firmware/esp8266 \
  -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0=/lanot \
  ghcr.io/hwinther/lanot/esp8266-rtos-sdk:3.4-57350732 \
  sh -c 'idf.py build && python3 tools/merge_bin.py build build/nodetest-esp8266.bin'
```

`idf.py -DLANOT_BOARD=<name> build` selects another [board profile](../boards/README.md). `nodemcu-esp12e`, the default, and
`lolin-d1-mini` have the same pins, so either image works on both boards. What differs is
the name in `uname`, and which updates the device takes.
`lanot-pcb-rev-c` is for a NodeMCU in the lanot carrier board, which has other pins. After changing `sdkconfig.defaults`, delete `sdkconfig` and `build`.

The web UI is included when it has been built first, as [for the other chips](../README.md#the-web-ui). It adds
about 1% of a slot and no RAM beyond some 100 bytes: it is sent from flash in pieces of 1 kB.

## Flashing

`nodetest-esp8266.bin` is one file for offset 0. In the artifact from CI it is for `nodemcu-esp12e`; the other one there has
the name of its board. The flash mode (DIO, 40 MHz, 4 MB) is in the image, and `esptool`
keeps it. Erase the first time, which removes MicroPython and its files:

```sh
esptool --chip esp8266 --port <port> erase-flash
esptool --chip esp8266 --port <port> write-flash 0x0 nodetest-esp8266.bin
```

The console is at 115200 baud. A line of garbage at the start is normal: the boot ROM uses 74880 baud.

| Offset | Size | Partition |
|---|---|---|
| `0x0` | 32 KiB | Bootloader, then the partition table at `0x8000` |
| `0xd000` | 8 KiB | `otadata`, which slot to start |
| `0xf000` | 4 KiB | `phy_init` |
| `0x10000` | 960 KiB | `ota_0` |
| `0x100000` | 32 KiB | `nvs`, settings and WiFi credentials |
| `0x110000` | 960 KiB | `ota_1` |
| `0x200000` | 2 MiB | `storage`, not used yet |

The settings are between the slots, in space that cannot be used otherwise, so writing the merged file again keeps
the WiFi credentials. `erase-flash` removes them. The table cannot be changed over the air later.

## Differences from the other chips

- **`Adc` answers 0 to 4095 as on every chip, but the hardware has 10 bits.** The value is scaled up, so it moves in steps of
  about 4 and has no extra resolution. The chip measures 0 to 1.0 V. NodeMCU and D1 mini boards have a divider that makes it
  0 to about 3.2 V on the pin A0; a bare module does not. The MicroPython version answers 0 to 1024 on ESP8266, so a client
  that reads the ADC sees values about four times as large after a board is moved over.
- The servers take 1 TCP and 2 HTTP clients at a time, with 2 more waiting, and requests to UDP are at most 512 bytes. `CMakeLists.txt` has all limits.
- The setup network is WPA2 only, as the SDK has no WPA3 for it. Joining a WPA3 network is supported by the SDK.
- The LED on the boards is on when the pin is low, hence `inverted = true` in the configuration.
- GPIO 1 and 3 (console) and 6 to 11 (flash) are refused. GPIO 16 is refused for everything but input and output, because it
  has no open drain.
- One pin can have two names, for devices that cannot be connected at the same time. See [Choices](#choices).
- A NeoPixel chain has at most 64 LEDs.
- `sysinfo` only counts data memory. The SDK's own number includes instruction memory, which buffers cannot use.
- `stats`, on the console or over the network, shows free memory, the lowest it has been, and how much stack each task never used.

## Choices

There are fewer pins than devices, so some exclude each other. `nodetest.esp8266.conf` has everything that can be
detected turned on, and the rest off:

| Board | Either | Or |
|---|---|---|
| All | `Dht11` | `Dht22`, on the same pin |
| `nodemcu-esp12e`, `lolin-d1-mini` | `Ds18x20` and `NeoPixel` | `MAX7219` |
| `lanot-pcb-rev-c` | `Led` | `NeoPixel` |

A module that wants a pin that one before it has under another name does not start, and the log says `GPIO 14 is used twice, as
np0 and as spi0.sck` or the like. This check is in the core, for all chips. It does not see two modules that have the same name
for a pin, as that is how devices share a bus. The Hal refuses it if the uses differ, such as an LED on the pin of a DHT.

## Buses

The chip has no I2C controller, no RMT, and a hardware SPI that would take GPIO 12 and 15 as well. So everything is done
on GPIO, in `bit_bang.hpp`. "Interrupts off" includes those of the WiFi hardware, which `portENTER_CRITICAL()` lets through.
**All times are computed for 160 MHz, or follow from the simulated wires in the tests. None was measured.**

| Bus | Interrupts off at a time | Longest | How |
|---|---|---|---|
| I2C | never | 0 | The clock can wait as long as it likes, so interrupts and other tasks run at any point. 400 kHz at most, and 100 kHz to look for a device. A full picture on the SSD1306 takes about 25 ms |
| 1-Wire | 6 us to write a 1, 14 us to read, 60 us to write a 0 | 70 us, once in each reset | One bit at a time. The 480 us of a reset are with interrupts on. Reading one DS18B20 is about 160 bits |
| DHT | one bit, 76 to 120 us | about 400 us, when the line gets stuck | 40 times in 4 to 5 ms. Interrupts are let in at the start of the low part of each bit. Other tasks wait for all of it. An interrupt over 45 us there makes the reading fail, not come out wrong |
| NeoPixel | 31 us, one LED | the same | Interrupts are let in between two LEDs. One over 5 us could make the LEDs start over, so everything is sent again, up to 4 times. Other tasks wait: 0.3 ms and 31 us for each LED, for each attempt |
| MAX7219 | never | 0 | The driver writes the pins itself, as on the other chips |

- The SDK's own I2C driver is not used: it does a whole transfer with interrupts off, tens of milliseconds for a display,
  ignores the timeout, and sends no stop after a missing acknowledge.
- An I2C device may hold the clock for the timeout of the transfer, 20 ms and twice the time on the wire. One that holds the data line,
  because it was interrupted in the middle of a byte, gets up to 9 clocks and a stop.
- After a NeoPixel transfer that was disturbed 4 times the command fails, and the LEDs may show something wrong until the next one.
  Whether that happens with WiFi traffic has to be seen on a board.
- The core is locked while a command or a step of `LocalEvents` runs, so a client can wait about 25 ms longer while the display
  is drawn, and 0.75 s when somebody reads a DS18B20. That is the same on the other chips.

## Memory

| | Bytes |
|---|---|
| Static data memory | 26,068, or 26,100 with a public key. 68 of it is for the name of the device. It was 25,060 without drivers, updates and signed commands |
| Heap for the devices | 1,460 with all of them connected, 1 kB of it for the picture of the SSD1306 |
| Stack of the task `events` | 3,072, and about 100 for the task |
| **Expected free** | **about 16,300** with everything connected, of 22,040 before, and **11,400** at the lowest, of 17,212 |

The last line is what was measured on a board with the first step, minus the lines above, so it has to be measured too. To get
back about 3 kB, take `[LocalEvents events]` out of the configuration: then the task is not started. What an update needs on
top is [below](#memory-during-an-update).

Drivers run on the task that asks: `lanot_server` for the network, `console`, and `events` for the display. On the emulated CPU
the deepest command of the drivers takes 2,500 bytes over HTTP, 260 more than the deepest without them, and 1,656 on the
console, 184 more. Checking a signature takes 2,496 in all, also when it is for a new name or another address for updates, without what NVS needs when the counter or the name is saved. The updates of the display take 1,952. The Hal, the sockets, the console and interrupts come on top. So
about 2,100 of 6,144 should stay unused in `lanot_server`, 1,200 of 4,096 in `console`, and 800 of 3,072 in `events`.

## Updates over the network

A signed image over plain HTTP, without TLS; decided on 2026-12-25. Without the drivers about 22 kB of memory was free in normal
use and 29 kB with the servers stopped, and TLS needs 17 kB in one piece plus the handshake. The firmware is not secret. What matters is
that a device never runs an image that its owner has not signed, and TLS would not add to that.

**Tested on a computer and on an emulated ESP8266 CPU only. The download, writing to flash, changing slots and going back
have not run on a chip.** Part 6.6 of the [hardware test plan](../../../docs/hardware-test-plan.md) is for that.

**An image that was built without a public key has no updates over the network**, and the image from CI is one of those.
It says so in the log at startup, in `oe`, and in the answer to `ota`.

### What the owner does

`<private>` is a folder on a machine or token that is backed up, `<public>` one with nothing secret in it. The private key
never comes near the build, this repository or the device. The commands are run from the root of the repository.

```sh
# Once: the key pair. openssl asks for a password for the private key
openssl ecparam -name prime256v1 -genkey -noout | openssl ec -aes256 -out <private>/lanot-ota.key.pem
openssl ec -in <private>/lanot-ota.key.pem -pubout -out <public>/lanot-ota.pub.pem

# Every release, for each board profile in use: build with the public key
docker run --rm -v "$PWD:/lanot" -v "<public>:/keys:ro" -w /lanot/src/firmware/esp8266 \
  -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0=/lanot \
  ghcr.io/hwinther/lanot/esp8266-rtos-sdk:3.4-57350732 \
  sh -c 'idf.py -DLANOT_BOARD=<board> -DLANOT_OTA_PUBLIC_KEY=/keys/lanot-ota.pub.pem build && python3 tools/merge_bin.py build build/nodetest-esp8266-<board>.bin'

# Every release, for each board profile in use: sign, before the next build. The last folder gets the file
image=src/firmware/esp8266/build/lanot-nodetest-esp8266
src/firmware/tools/ota_image.py prepare $image.bin <public>/lanot-ota.pub.pem to-sign
openssl dgst -sha256 -sign <private>/lanot-ota.key.pem -out signature to-sign
src/firmware/tools/ota_image.py attach $image.bin to-sign signature .
src/firmware/tools/ota_image.py show lanot-nodetest-esp8266-<board>.ota.bin
```

1. Tell each device where the signed files will be, with `ou url=<address>` on its console after step 2, or in
   [another way](../components/prometheus_ota/README.md#the-address-on-the-device). It is stored on the device. `url` under `[Ota ota]` in
   `../devices/nodetest/nodetest.esp8266.conf` does the same for all devices with your own build. It can be any web server that serves plain HTTP, such as [the hub](../../hub/README.md#updates-from-the-hub). One that answers requests for a part of a file saves reading it twice. The device puts its
   own board in the place of `{board}`, so this is right for all of them:
   `ou url=http://<server>/lanot-nodetest-{target}-{board}.ota.bin`. A NodeMCU in the carrier board then asks for
   `lanot-nodetest-esp8266-lanot-pcb-rev-c.ota.bin`. With the names filled in it can have 191 characters.
2. Build, and flash `nodetest-esp8266-<board>.bin` over USB once. A device without a key cannot get one over the network.
3. For an update: commit, build, sign, put each `.ota.bin` at its address, and send `ota` to the device.

- **A device only takes an image for its own board profile.** `ota_image.py` reads the board from the image and puts it in the
  part that is signed, and `attach` names the file after it. If another one is at the address, `oe` says for example
  `the image is for another board: lanot-pcb-rev-c, not nodemcu-esp12e`, and nothing has happened. That also goes for
  `nodemcu-esp12e` and `lolin-d1-mini`, although they have the same pins. To change the board of a device, use USB.
- The version comes from `git describe` and the last tag like `v1.2.3`, so the build needs the tags of the repository. It
  passes over other tags, such as `hub-v1.2.3` for [the hub](../../hub/deploy/README.md#releasing) and `v1.2.3-something`. Without
  a version the build stops. **A device only takes a newer version**: a higher tag, or more commits since the
  same one. Changes that are not committed do not count. To undo a release, publish the old code under a newer version, or
  use USB.
- To change keys, give both files, separated by a semicolon and in quotes, sign that image with the old key, and use the new
  one when every device runs it. If the private key is lost, only USB helps. If it is stolen, change keys: whoever has
  it can sign for every device that knows it.
- `ota_image.py` warns when an image does not know the key it is signed with.

### During an update

`om`, `op`, `oe`, `ov` and `ot` answer as on the other chips, but the servers are stopped from the moment something new was
found. After that only the serial console answers, until the device has restarted, or until the servers are back because it
failed. `oe` then tells why. If they do not come back within half a minute, the device restarts.

### Going back

The bootloader of this SDK has no rollback, so the image does it: `start_trial()` runs first in `app_main`.

- Before a new image starts for the first time, a record is stored in NVS. The new image counts its starts there, before
  it does anything else. `ot` answers `True` from then until it is confirmed. **At the fourth start without having been confirmed it goes back** to the other slot.
- It is confirmed, and the record removed, when it has been on the network with its servers for a minute. A network that is
  off, and a device without credentials, are covered by [the same rules](../components/prometheus_ota/README.md#when-a-new-image-is-confirmed)
  as on the other chips.
- After 15 minutes without that it restarts by itself, which counts as a start. An image that runs but does not get onto the
  network is gone after 45 minutes, without anyone at the device.
- The counter is in NVS and not in RTC memory, because RTC memory is lost with the power: the most likely thing to happen to
  a device that does not answer is that someone unplugs it, and that would have made a bad image permanent. It is written
  once per installation, once per start on trial and once at the end, five times at most, and never in normal operation.

**What it cannot save:** an image that crashes or hangs before `start_trial()`, so in the bootloader, the start of the SDK,
a constructor or `nvs_flash_init()`; and an image that hangs later without restarting, until someone turns the power off
and on, except while it waits for the network. Those need a USB cable. If the new image finds NVS in a format it does not
know, it erases it, and the record with it; the SDK is pinned to one version, so that should not happen.

### What an attacker on the network can do

Whoever can change what the device receives, or pretend to be the server or the DNS server:

| Attempt | Result |
|---|---|
| Send an image that is not signed, is changed, or is signed with another key | Refused before anything is written. If only the second transfer is changed, it is written but never bootable |
| Switch the check off, by command or from the server | Not possible. It is decided when the image is built |
| Point the device to another server | Not without its key, also when `allow_unsigned` is on, or the setup network. The check of the image is the same then |
| Send an old signed image, with a known hole | Refused, because the version is part of what is signed |
| Hold updates back, or offer a signed version that is newer than the running one but not the newest | **Not prevented.** The device does not know what the newest is. `version` tells what it runs |
| Send a signed image for another chip, another device or another board profile | Refused by the names, which are part of what is signed, before anything is written |
| Cut the transfer off, or send more or less than announced | Refused. What was written is not bootable |
| Send very slowly | Ends after 5 minutes in total. The servers are only stopped if a valid trailer came first |
| Redirect | Refused |
| Read the image | Possible. There are no secrets in it |

`ota` and `reset` need a [signature](../../../docs/command-authentication.md) with the key of the device. Whoever has that key, or
anyone if the image was built with `allow_unsigned = true` and the device has no key, can still do the following. The images have that
option [for now](https://github.com/hwinther/lanot/issues/85).


- send `ota` as often as once a minute: one short transfer and one signature check each time, or the whole file from a server
  that cannot send a part. Nothing is written, and the servers keep running, unless there is a newer signed image.
- send `reset` three times within the first minute of a new image, which undoes the update, to the image before it. It can be
  started again.
- if they also control the connection, offer the same good update again after that, and wear out the flash at one round every
  few minutes. It takes a hundred thousand rounds, and the owner sees the device disappear long before.

### What it takes

| | |
|---|---|
| Flash, for updates | 10,160 bytes without a key, 25,968 with one, 2,016 of it for the address on the device |
| App image with the drivers and the web UI | 602,464 without a key, 618,448 with one, 63% of a slot. Signed commands take 6,816 of it |
| Static memory | About 400 bytes |
| Stack of a whole update | 3,460 bytes, on the emulated CPU; the task has 5,120 |
| Heap | About 4,640 bytes for a signature check, it differs a little per key and 1,552 for the update, plus the stack and one connection |

The cryptography costs almost nothing in flash, because WPA3 had already brought it. The stack does not include the
sockets, the resolver, NVS and logging: those run above the deepest point, not below it, but only a board can show it. The
log line `update: ... bytes of stack never used` has the number.

### Memory during an update

Expected with every device connected, from the numbers above. Not measured, and without the connection, which takes 1 to 2 kB
while it is open:

| | Free |
|---|---|
| Before | 16,300 |
| The signature is checked for the first time, with the servers running and the connection closed | **4,900** |
| Downloading, the servers stopped | 16,600 |
| The signature is checked again | 12,100 |

So an update fits together with the drivers. The first check is the tight place: if a client causes the largest dip seen so
far, 4.8 kB, at that moment, only about 100 bytes are left. If memory runs out there, nothing has been written, and the check
fails; but other tasks could run out too. Without `LocalEvents` there would be 3.2 kB more. Part 6.6 of
the [hardware test plan](../../../docs/hardware-test-plan.md) measures it. If less than 3,000 bytes are left, the next step is to stop
the display task during an update, not to leave `LocalEvents` out.

`LocalEvents` keeps running during an update, and the display shows sensor values, not progress. It takes no more memory
then, and writing to flash and drawing wait for each other. Its stack stays taken.

## Not done yet

| What | Notes |
|---|---|
| TLS | Not planned: too little memory. Updates are signed instead |
