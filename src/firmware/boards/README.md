# Board profiles

A board profile maps logical pin names to the GPIOs of one board or adapter, so that drivers and device configurations
never name a GPIO directly. One profile is built into the image, and its name shows up in `uname`.

| Profile | Chip | State |
|---|---|---|
| `nodemcu-32s` | `esp32` | not tried on a board |
| `esp32-c6-devkitc-1` | `esp32c6` | placeholder, pins not checked against the board |
| `esp32-s31-coreboard` | `esp32s31` | placeholder, pins not checked against the board |
| `nodemcu-esp12e` | `esp8266` | not tried on a board |
| `lolin-d1-mini` | `esp8266` | not tried on a board |

Each chip has a default; `-DLANOT_BOARD=<name>` selects another one. The format is described at `BoardProfile` in
`components/prometheus_core/include/prometheus/config.hpp`.

## Breadboard pins

The names are the same on every board, so that one device configuration fits all of them.

| Pin | Used for | `nodemcu-32s` | `esp32-c6-devkitc-1` | `esp32-s31-coreboard` |
|---|---|---|---|---|
| `i2c0.sda`, `i2c0.scl` | I2C. Needs pull-ups, 4.7 kohm to 3.3 V; most modules have them | 21, 22 | 6, 7 | 8, 9 |
| `dht0` | DHT11, DHT22. Pull-up of 4.7 to 10 kohm; the ones on a small board have it | 27 | 10 | 10 |
| `ow0` | 1-Wire, for DS18B20. Pull-up of 4.7 kohm | 26 | 11 | 11 |
| `np0` | NeoPixel data | 25 | 8, on the board | 60, on the board |
| `spi0.sck`, `spi0.mosi`, `spi0.cs` | MAX7219: CLK, DIN, CS | 18, 23, 19 | 19, 20, 21 | 12, 13, 14 |
| `led0` | LED | 2, on the board | 18 | 2 |
| `adc0` | Analog input | 36 | 2 | 43 |

The ESP8266 profiles use other pins, listed in the files, and nothing uses them yet. That chip has so few that the MAX7219
shares pins with `ow0` and `np0`. Its `adc0` is A0, 0 to about 3.2 V because of a divider on the board.

`i2c1.sda` and `i2c1.scl` make a second bus on ESP32 and ESP32-S31. ESP32-C6 has one I2C controller.
