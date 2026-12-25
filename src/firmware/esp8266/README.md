# nodetest on ESP8266

The first step of the ESP8266 port: an image that boots, joins WiFi and serves the protocol, to measure on a board what
is left for the rest. For boards with 4 MB of flash. **It has not yet run on a board**: the first try on a NodeMCU stopped
in start-up code, which is corrected, and nothing after that point has been tried. What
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

## Not done yet

| What | Notes |
|---|---|
| Drivers and buses | Every bus method of the Hal answers `LANOT_ERR_NOT_SUPPORTED`, and `prometheus_drivers` is not in the image |
| - I2C | The SDK's driver is in software and does a whole transfer with interrupts off, which for a display is tens of milliseconds (from reading it, not measured). It also ignores the timeout and sends no stop after a missing acknowledge. Better written on GPIO here, with interrupts on |
| - 1-Wire | GPIO with interrupts off for one bit at a time, as on the other chips |
| - `LocalEvents` | Builds and passes its tests here. Needs the buses above |
| - DHT, NeoPixel | No RMT hardware. MicroPython turns interrupts off for the whole transfer; whether WiFi copes has to be tried |
| OTA | See below |
| TLS | Builds, see the findings. Free memory during a download has to be measured |

### What OTA needs here

- **A rollback of its own.** The bootloader has none: `esp_ota_mark_app_valid_cancel_rollback()` does not exist. Count
  boots of a new image in NVS or RTC memory, early in `app_main`, and call `esp_ota_set_boot_partition()` with the other slot
  after a few that were not confirmed. An image that does not reach `app_main` still needs a USB cable.
- **Pinned root certificates**, as the SDK has no certificate bundle for this chip.
- **The servers stopped during the download**, with `NetworkServer::request_stop()`, to have memory for TLS.
- `image_check` in `prometheus_ota` has no platform code. The rest of that component needs ESP-IDF 6.
