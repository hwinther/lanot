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
`lolin-d1-mini` have the same pins, so either image works on both boards; only the name in `uname` differs.
`lanot-pcb-rev-c` is for a NodeMCU in the lanot carrier board, which has other pins. After changing `sdkconfig.defaults`, delete `sdkconfig` and `build`.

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
| Static data memory | 25,088, against 25,060 without the drivers: they need little, and the smaller limits made up for it |
| Heap for the devices | 1,460 with all of them connected, 1 kB of it for the picture of the SSD1306 |
| Stack of the task `events` | 3,072, and about 100 for the task |
| **Expected free** | **about 17,400** with everything connected, of 22,040 before, and **12,600** at the lowest, of 17,212 |

The last line is the measured one of the first step minus the ones above, so it has to be measured too. To get back about
3 kB, take `[LocalEvents events]` out of the configuration: then the task is not started.

Drivers run on the task that asks: `lanot_server` for the network, `console`, and `events` for the display. On the emulated CPU
the deepest command of the drivers takes 2,484 bytes over HTTP, 260 more than the deepest without them, and 1,640 on the
console, 184 more. The updates of the display take 1,952. The Hal, the sockets, the console and interrupts come on top. So
about 2,100 of 6,144 should stay unused in `lanot_server`, 1,200 of 4,096 in `console`, and 800 of 3,072 in `events`.

## Not done yet

| What | Notes |
|---|---|
| OTA | See below |
| TLS | Builds, see the findings. Free memory during a download has to be measured |

### What OTA needs here

- **A rollback of its own.** The bootloader has none: `esp_ota_mark_app_valid_cancel_rollback()` does not exist. Count
  boots of a new image in NVS or RTC memory, early in `app_main`, and call `esp_ota_set_boot_partition()` with the other slot
  after a few that were not confirmed. An image that does not reach `app_main` still needs a USB cable.
- **Pinned root certificates**, as the SDK has no certificate bundle for this chip.
- **The servers stopped during the download**, with `NetworkServer::request_stop()`, to have memory for TLS.
- `image_check` in `prometheus_ota` has no platform code. The rest of that component needs ESP-IDF 6.
