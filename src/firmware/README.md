# C/C++ firmware

ESP-IDF v6.1.1 firmware for `esp32`, `esp32c6` and `esp32s31`, and a [separate project](esp8266/README.md) for ESP8266
with 4 MB of flash, which shares the components. The plan and the decisions behind it are in
[docs/cpp-firmware-plan.md](../../docs/cpp-firmware-plan.md).

| Path | Content |
|---|---|
| `components/` | Shared components. ESP-IDF picks up every component placed here. |
| `devices/<name>/` | One device: `main/`, `sdkconfig.defaults`, `partitions.csv`, and `<name>.conf` with the modules it runs. Files with `esp32c6` in the name are for that chip only |
| `devices/room-sensor/` | A sensor node for ESP32-C6 that sleeps on a battery, see [docs/battery-node.md](../../docs/battery-node.md) |
| `devices/bridge/` | `nodetest` with the [bridge](components/prometheus_bridge/README.md) for those nodes, and a configuration of its own |
| `esp8266/` | The project for ESP8266: build, flash, limits and what is missing, see [esp8266/README.md](esp8266/README.md) |
| `test/` | Host tests, see [Tests](#tests) |
| `tools/` | `ota_image.py`, which packs and signs images for updates, `send_command.py`, which signs and sends a [command](../../docs/command-authentication.md), and `node_nvs.py`, which makes what a [battery node](#a-battery-node) has stored |
| `boards/` | Board profiles: which GPIO a logical pin is on, see [boards/README.md](boards/README.md) |

## Building

Each chip gets its own build folder and `sdkconfig`, so switching between chips does not trigger a rebuild. Run this
from the repository root:

```sh
target=esp32   # or esp32c6, esp32s31
docker run --rm -v "$PWD:/lanot" -w /lanot/src/firmware \
  -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0=/lanot \
  ghcr.io/hwinther/lanot/esp-idf-6:6.1.1 \
  idf.py -B "build/$target" -DSDKCONFIG="build/$target/sdkconfig" -DIDF_TARGET="$target" build
```

`-DLANOT_DEVICE=<name>` selects another device than `nodetest`, and `-DLANOT_BOARD=<name>` another board profile than
the default one of the chip. After changing `sdkconfig.defaults`, delete the build folder: ESP-IDF only applies the
defaults when `sdkconfig` does not exist yet.

### A battery node

`room-sensor` is a device of its own, for `esp32c6` only, with an image for each node. Copy the example for the board from
[`devices/room-sensor/`](devices/room-sensor/) to a file of yours, set the room and the address of the bridge, and build with
that. The board is `xiao-esp32c6` or `room-sensor-01a`:

```sh
board=xiao-esp32c6
conf=/absolute/path/to/office.conf
docker run --rm -v "$PWD:/lanot" -v "$conf:/node.conf:ro" -w /lanot/src/firmware \
  -e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0=/lanot \
  ghcr.io/hwinther/lanot/esp-idf-6:6.1.1 \
  idf.py -B "build/room-sensor-$board" -DSDKCONFIG="build/room-sensor-$board/sdkconfig" -DIDF_TARGET=esp32c6 \
  -DLANOT_DEVICE=room-sensor -DLANOT_BOARD="$board" -DLANOT_CONF=/node.conf build merge-bin -o room-sensor.bin
```

Or take the image from CI, without a configuration of its own, and store one on the node, with the key and the WiFi network for
updates if it is to have them. `$private` is a folder outside the repository:

```sh
docker run --rm -v "$PWD:/lanot:ro" -v "$private:/private" -w /private ghcr.io/hwinther/lanot/esp-idf-6:6.1.1 \
  python /lanot/src/firmware/tools/node_nvs.py --conf office.conf --key-file office.key --wifi-file wifi.txt office-nvs.bin
```

[docs/battery-node.md](../../docs/battery-node.md#preparing-a-node) has the files and how to write the result. `ota.bin` in the build folder is
the file for updates. Its name does not have the board, so add that when you publish it.

The keys are in [prometheus_battery](components/prometheus_battery/README.md#configuration). Flashing a board that sleeps is in
[docs/battery-node.md](../../docs/battery-node.md#flashing-a-node-that-sleeps).

### The bridge for battery nodes

An always-on node that listens to the ones that sleep. For `esp32`, `esp32c6` and `esp32s31`, as above with `-DLANOT_DEVICE=bridge` and a build folder of
its own, or from CI, `bridge-<target>.bin`. Setting it up is in [prometheus_bridge](components/prometheus_bridge/README.md).

### Flash layout

For 4 MB of flash. The table cannot be changed safely over OTA, only by reflashing over USB.

| Partition | `esp32`, `esp32s31` | `esp32c6` |
|---|---|---|
| Partition table | `0x10000` | `0x10000` |
| `nvs` | `0x11000`, 48 KiB | `0x11000`, 48 KiB |
| `otadata` | `0x1D000`, 8 KiB | `0x1D000`, 8 KiB |
| `nvs_keys` | `0x1F000`, 4 KiB | `0x1F000`, 4 KiB |
| `ota_0` | `0x20000`, 1536 KiB | `0x20000`, 1984 KiB |
| `ota_1` | `0x1A0000`, 1536 KiB | `0x210000`, 1984 KiB |
| `modules` | `0x320000`, 896 KiB | none |

`modules` is reserved for modules loaded at runtime, which ESP32-C6 does not get. The boot log tells which slot is running
and where `modules` is. It has an error line if `modules` is missing, or if an ESP32-C6 has one.

### The web UI

The device serves the page from [`src/ui`](../ui/README.md) at `http://<address>:8080/`. The build image has no Node.js, so the
page is built first, with Docker:

```sh
docker build --target dist --output src/ui/dist -f src/ui/Dockerfile .
```

The firmware build takes `src/ui/dist/index.html.gz` if it is there. Otherwise it warns, and the device answers 404 at `/`;
everything else works. To choose, add this to `idf.py`:

| Option | Meaning |
|---|---|
| `-DLANOT_WEB_UI=<path>` | This file, as an absolute path. The build stops if it does not exist. CI uses this |
| `-DLANOT_WEB_UI=OFF` | No page, and no warning |
| `-DLANOT_WEB_UI=` | Back to the default |

A build folder that was configured before the page was there needs `idf.py ... reconfigure` once. After that, a new page is
picked up by itself.

## Trying commands

The firmware takes the commands of the MicroPython version over UDP and TCP on port 9195, as HTTP/JSON on port 8080, and
on the serial console (`idf.py monitor`, or any terminal at 115200 baud). On the console, arguments come after a space:

```
cap
ar b0 b1 bv
bv value=true
True
```

More in [prometheus_platform_idf](components/prometheus_platform_idf/README.md) for the console and
[prometheus_server](components/prometheus_server/README.md) for the network. The drivers for connected devices are listed in
[prometheus_drivers](components/prometheus_drivers/README.md).

These work on the console only, at any time:

| Command | What it does |
|---|---|
| `connect <ssid>:<password>` | Tries the network, and stores it once it has worked. The password shows as stars. |
| `forget` | Erases the stored network and opens the setup network |
| `setup` | Opens the setup network for 5 minutes |
| `key <64 hex digits>` | Stores the device key, or replaces it. It shows as stars. `key none` removes it, `key` tells if there is one |

Over the network, `connect` and the `Network` commands `wc`, `wf`, `wa` and `wn` only work while the setup network is open.

**Commands that restart, update or reconfigure the device need a signature over the network:** `reset`, `die`, `ota` and `os`,
`ou` (where updates come from), setting the clock with `dsv`, and `connect`, `wc`, `wf`, `wa` and setting the `name` from outside the setup network. The console may run all of them. A device
without a key refuses them over the network. How to make a key and what a signed command looks like is in
[command-authentication.md](../../docs/command-authentication.md). For now `allow_unsigned = true` in the nodetest configurations opens
them all but `ou` on a device without a key, see [issue 85](https://github.com/hwinther/lanot/issues/85).

## A name for each device

Devices with the same firmware are all `NodeTest` and all have the host name `nodetest`. To tell them apart, give each one a name:

| | |
|---|---|
| `name` | Answers the name, or `None`. Anyone may ask |
| `name Stue, vinduet` | Sets it, and answers `ok` or what is wrong with it. Over HTTP it is `/name?value=Stue%2C%20vinduet` |
| `name none` | Removes it. So does an empty one |

It can be set on the serial console, on the setup network (the setup page has a field for it), and with a
[signature](../../docs/command-authentication.md) from anywhere else. Over UDP and TCP, a name with `&` only works in the form
`name <name>`, since arguments are not decoded there.

**What can be a name:** 1 to 48 bytes of UTF-8. `æ`, `ø` and `å` take two each, most emoji four. Letters of any language, digits,
punctuation and single spaces inside it are fine. Not allowed are control characters and line breaks, characters that turn the
direction of the text around them, and spaces and other characters that nobody sees. Spaces at the ends are cut off.

**What it changes:**

- `name` in `/schema/v2`, which the [web page](../ui/README.md) and the [hub](../hub/README.md) show. It counts at once.
- **The host name**, which the router gets with DHCP, from the next time the device joins a network. It is made of the letters and
  digits: `Stue, vinduet` becomes `stue-vinduet`, and `Blåbær på kjøkkenet` becomes `blabaer-pa-kjokkenet`. If nothing is left, it
  is the one from `device` in the configuration. Two devices with the same name have the same host name. The firmware has no mDNS.

**What it does not change:**

- **`uname`**, and `device` in the schema. They say what kind of device it is. Clients split `uname` at the spaces, and the hub
  compares the kind with what was approved, so a new name does not make it another device.
- **The setup network** is always `<device>-<end of the MAC address>`, such as `nodetest-0abcde`. This is what the instructions tell
  to look for, it is different for each device already, and everyone in range can read it.

The name is in NVS and stays there during updates and restarts. **`forget` keeps it**, because that is for a device that moves to
another network or gets a new router, and it is still the same device. Before giving a device away, use `erase-flash`, which
also takes the device key and the WiFi credentials.

A [battery node](../../docs/battery-node.md) has no commands, so it has no such name.

## First flash

Nothing here has run on a board yet. This is for a NodeMCU-32S, where everything happens over the USB cable.

1. Build for `esp32` as above. On a Linux machine with the board and Docker, add `-it --device /dev/ttyUSB0` to that
   command and end it with this instead of `build`:

   ```sh
   idf.py -B build/esp32 -DSDKCONFIG=build/esp32/sdkconfig -DIDF_TARGET=esp32 -p /dev/ttyUSB0 erase-flash flash monitor
   ```

   For a machine that only has `esptool`, end it with `build merge-bin -o nodetest-esp32.bin`, copy
   `build/esp32/nodetest-esp32.bin`, and run this with the port of the board:

   ```sh
   esptool --chip esp32 --port <port> erase-flash
   esptool --chip esp32 --port <port> write-flash 0x0 nodetest-esp32.bin
   ```

   Hold the BOOT button if the flashing does not start. Erasing removes whatever was there before, such as MicroPython.
   Leave `erase-flash` out later on: it also erases the WiFi credentials, and so does the merged file.
2. On the serial console, try `cap`, `uname`, `b1` (the blue LED goes on), `b0` and `ar`.
3. The console also shows the name and password of the setup network, `nodetest-` and six characters. So does an SSD1306,
   if one is connected, together with a QR code that joins a phone to it. There are three
   ways to get the board onto your own network:
   - type `connect <ssid>:<password>` on the console, or
   - join the setup network with a phone or computer, open <http://192.168.4.1:8080/> and fill in the
     [form](../ui/README.md#wifi-setup), or
   - join it with a computer and send the same command there, over TCP:

     ```sh
     printf 'connect <ssid>:<password>\r\n' | nc -w3 192.168.4.1 9195
     ```

   `wm` tells how it goes, `we` why it failed, and `wi` the address. The setup network closes 10 seconds after the
   connection is made. It also closes after 5 minutes without anyone joining it; type `setup` to open it again.
4. From a computer on the same network:

   ```sh
   ip=192.0.2.10   # what wi answered
   curl -i http://$ip:8080/version
   curl http://$ip:8080/api/blue_led/on
   curl http://$ip:8080/schema/v2
   curl --compressed http://$ip:8080/          # the web UI, or open it in a browser
   printf 'version\r\n' | nc -u -w1 $ip 9195
   printf 'cap\r\nwm\r\nquit\r\n' | nc -w3 $ip 9195
   ```
5. Type `reset`. The board should be back at the same address by itself.
6. Give it a [device key](../../docs/command-authentication.md#the-key), or anyone on the network can use `reset` and `ota`.

## Updating over the network

Releases are in [`docs/firmware-release.md`](../../docs/firmware-release.md). With your own build:

The build also writes `build/<target>/lanot-nodetest-<target>.ota.bin`. Put it on a web server with HTTPS and a publicly
issued certificate, and [tell the device](components/prometheus_ota/README.md#the-address-on-the-device) with `ou url=<address>` on its console. The
command `ota` then fetches it; `om`, `op` and `oe` tell how it goes. See
[prometheus_ota](components/prometheus_ota/README.md) for what is checked, and how to sign images. ESP8266 does it
[differently](esp8266/README.md#updates-over-the-network).

## Display and statistics

With an SSD1306 connected, the sensor values are shown and updated every 5 minutes. `[LocalEvents events]` in
`devices/nodetest/nodetest.conf` changes that or turns it off. While the setup network is open, the display shows a QR
code to join it with, and its name and password, instead; `setup = false` in the same section turns that off. See
[prometheus_local_events](components/prometheus_local_events/README.md).

`stats`, on the console or over the network, tells how much memory is free and how much stack each task has never used, in
bytes. `cap` does not list it.

`reset_enabled = false` in `nodetest.conf` turns off `reset` and `die`, on the serial console too.

## Tests

Run from the root of the repository. The build fails if a test fails. CI runs all of them.

```sh
docker build --target test -f src/firmware/test/Dockerfile .
docker build -f src/firmware/components/prometheus_net/test/Dockerfile .
docker build -f src/firmware/test/lx106/Dockerfile .
```

The first also starts every `devices/*/*.conf` on every `boards/*.conf`, so a mistake in one of them is found there.
The last runs the tests of the core, the drivers and signed updates on an emulated ESP8266 CPU.

The first also runs the Python clients in `deploy/clients` and `test/clients` against the real servers with made-up devices,
and against the MicroPython servers on CPython, see `test/client_test.py`.
`--target html5ui` does the same with `src/gui/html5ui` in a browser. It is not part of CI.

The code in the clients that sends and receives comes from the templates in `src/core/client_proxy_generator.py`. After a
change there, bring the clients up to date:

```sh
cd src/core
PYTHONPATH=../../tools/micropython-mockup python3 client_proxy_generator.py refresh ../../deploy/clients/*client*.py
```
