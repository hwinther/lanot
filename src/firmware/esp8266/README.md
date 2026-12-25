# nodetest on ESP8266

The first step of the ESP8266 port: an image that boots, joins WiFi and serves the protocol, to measure on a board what
is left for the rest. For boards with 4 MB of flash. It has run on one NodeMCU: it boots, opens the setup network, scans,
serves the page and joins a network. The numbers from that are in the findings. What
to check is in part 6 of the [hardware test plan](../../../docs/hardware-test-plan.md), and why it looks like
this in the [findings](../../../docs/esp8266-port-findings.md).

It is a project of its own because it builds with ESP8266_RTOS_SDK. ESP-IDF 6 would also pick up an ESP8266 component in
`components/` and fail on it. What is shared comes from there:

| Part | From |
|---|---|
| Core, servers | `../components/prometheus_core`, `../components/prometheus_server`, unchanged, with the smaller limits in `CMakeLists.txt` |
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

`idf.py -DLANOT_BOARD=lolin-d1-mini build` selects the other board profile. The two have the same pins, so either image works
on both boards; only the name in `uname` differs. After changing `sdkconfig.defaults`, delete `sdkconfig` and `build`.

The web UI is included when it has been built first, as [for the other chips](../README.md#the-web-ui). It adds
about 1% of a slot and no RAM beyond some 100 bytes: it is sent from flash in pieces of 1 kB.

## Flashing

`nodetest-esp8266.bin` is one file for offset 0. The flash mode (DIO, 40 MHz, 4 MB) is in the image, and `esptool`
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
- GPIO 1 and 3 (console) and 6 to 11 (flash) are refused. There is no check for one pin with two uses.
- `sysinfo` only counts data memory. The SDK's own number includes instruction memory, which buffers cannot use.
- `stats`, on the console or over the network, shows free memory, the lowest it has been, and how much stack each task never used.

## Updates over the network

A signed image over plain HTTP, without TLS; decided on 2026-12-25. About 22 kB of memory is free in normal use and 29 kB
with the servers stopped, and TLS needs 17 kB in one piece plus the handshake. The firmware is not secret. What matters is
that a device never runs an image that its owner has not signed, and TLS would not add to that.

**Tested on a computer and on an emulated ESP8266 CPU only. The download, writing to flash, changing slots and going back
have not run on a chip.** Part 6.5 of the [hardware test plan](../../../docs/hardware-test-plan.md) is for that.

**An image that was built without a public key has no updates over the network**, and the image from CI is one of those.
It says so in the log at startup, in `oe`, and in the answer to `ota`.

### What the owner does

`<private>` is a folder on a machine or token that is backed up, `<public>` one with nothing secret in it. The private key
never comes near the build, this repository or the device. The commands are run from the root of the repository.

```sh
# Once: the key pair. openssl asks for a password for the private key
openssl ecparam -name prime256v1 -genkey -noout | openssl ec -aes256 -out <private>/lanot-ota.key.pem
openssl ec -in <private>/lanot-ota.key.pem -pubout -out <public>/lanot-ota.pub.pem

# Every release: build with the public key
docker run --rm -v "$PWD:/lanot" -v "<public>:/keys:ro" -w /lanot/src/firmware/esp8266 \
  -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0=/lanot \
  ghcr.io/hwinther/lanot/esp8266-rtos-sdk:3.4-57350732 \
  sh -c 'idf.py -DLANOT_OTA_PUBLIC_KEY=/keys/lanot-ota.pub.pem build && python3 tools/merge_bin.py build build/nodetest-esp8266.bin'

# Every release: sign
image=src/firmware/esp8266/build/lanot-nodetest-esp8266
src/firmware/tools/ota_image.py prepare $image.bin <public>/lanot-ota.pub.pem to-sign
openssl dgst -sha256 -sign <private>/lanot-ota.key.pem -out signature to-sign
src/firmware/tools/ota_image.py attach $image.bin to-sign signature lanot-nodetest-esp8266.ota.bin
src/firmware/tools/ota_image.py show lanot-nodetest-esp8266.ota.bin
```

1. Set `url` under `[Ota ota]` in `../devices/nodetest/nodetest.esp8266.conf` to where the signed file will be, on any web
   server that serves plain HTTP. One that answers requests for a part of a file saves reading it twice.
2. Build, and flash `nodetest-esp8266.bin` over USB once. A device without a key cannot get one over the network.
3. For an update: commit, build, sign, put the `.ota.bin` at the address, and send `ota` to the device.

- The version comes from `git describe`, so the build needs the tags of the repository, and the last tag has to look like
  `v1.2.3`. The build stops if it does not. **A device only takes a newer version**: a higher tag, or more commits since the
  same one. Changes that are not committed do not count. To undo a release, publish the old code under a newer version, or
  use USB.
- To change keys, give both files, separated by a semicolon and in quotes, sign that image with the old key, and use the new
  one when every device runs it. If the private key is lost, only USB helps. If it is stolen, change keys: whoever has
  it can sign for every device that knows it.
- `ota_image.py` warns when an image does not know the key it is signed with.

### During an update

`om`, `op`, `oe` and `ov` answer as on the other chips, but the servers are stopped from the moment something new was
found. After that only the serial console answers, until the device has restarted, or until the servers are back because it
failed. `oe` then tells why. If they do not come back within half a minute, the device restarts.

### Going back

The bootloader of this SDK has no rollback, so the image does it: `start_trial()` runs first in `app_main`.

- Before a new image starts for the first time, a record is stored in NVS. The new image counts its starts there, before
  it does anything else. **At the fourth start without having been confirmed it goes back** to the other slot.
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
| Switch the check off, by command or from the server | Not possible. It is decided when the image is built, and no command takes a URL |
| Send an old signed image, with a known hole | Refused, because the version is part of what is signed |
| Hold updates back, or offer a signed version that is newer than the running one but not the newest | **Not prevented.** The device does not know what the newest is. `version` tells what it runs |
| Send a signed image for another chip or another device | Refused by its name, which is part of what is signed |
| Send a signed image for the same device with another board profile | **Not prevented**, because the board is not in the name. The two boards there are have the same pins |
| Cut the transfer off, or send more or less than announced | Refused. What was written is not bootable |
| Send very slowly | Ends after 5 minutes in total. The servers are only stopped if a valid trailer came first |
| Redirect | Refused |
| Read the image | Possible. There are no secrets in it |

And whoever can send commands, which are not authenticated:

- `ota` as often as once a minute: one short transfer and one signature check each time, or the whole file from a server that
  cannot send a part. Nothing is written, and the servers keep running, unless there is a newer signed image.
- `reset` three times within the first minute of a new image undoes the update, to the image before it. It can be started
  again.
- Someone who also controls the connection can offer the same good update again after that, and wear out the flash at one
  round every few minutes. It takes a hundred thousand rounds, and the owner sees the device disappear long before.

### What it takes

| | |
|---|---|
| Flash, image without a key | 7,904 bytes more than before |
| Flash, image with a key | 23,424 bytes more than before: 547,760 without the web UI, 56% of a slot |
| Static memory | 392 bytes |
| Stack of a whole update | 3,364 bytes, on the emulated CPU; the task has 5,120 |
| Heap | About 4,640 bytes for a signature check, it differs a little per key and 1,472 for the update, plus the stack and one connection |

The cryptography costs almost nothing in flash, because WPA3 had already brought it. The stack does not include the
sockets, the resolver, NVS and logging: those run above the deepest point, not below it, but only a board can show it. The
log line `update: ... bytes of stack never used` has the number.

## Not done yet

| What | Notes |
|---|---|
| Drivers and buses | Every bus method of the Hal answers `LANOT_ERR_NOT_SUPPORTED`, and `prometheus_drivers` is not in the image |
| - I2C | The SDK's driver is in software and does a whole transfer with interrupts off, which for a display is tens of milliseconds (from reading it, not measured). It also ignores the timeout and sends no stop after a missing acknowledge. Better written on GPIO here, with interrupts on |
| - 1-Wire | GPIO with interrupts off for one bit at a time, as on the other chips |
| - `LocalEvents` | Builds and passes its tests here. Needs the buses above |
| - DHT, NeoPixel | No RMT hardware. MicroPython turns interrupts off for the whole transfer; whether WiFi copes has to be tried |
| TLS | Not planned: too little memory. Updates are signed instead |
