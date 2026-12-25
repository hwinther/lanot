# Board profiles

A board profile maps logical pin names to the GPIOs of one board or adapter, so that drivers and device configurations
never name a GPIO directly. One profile is built into the image, and its name shows up in `uname`.

**The name is also part of what an update is checked against, so renaming a profile is a breaking change:** devices that run
the old name refuse every image with the new one, and need a USB cable. It has at most 23 letters, digits, `-`, `_` and `.`,
and is the file name without `.conf` and the line `board =` in the file, which a host test compares.

| Profile | Chip | State |
|---|---|---|
| `nodemcu-32s` | `esp32` | not tried on a board |
| `esp32-c6-devkitc-1` | `esp32c6` | placeholder, pins not checked against the board |
| `xiao-esp32c6` | `esp32c6` | For [battery nodes](../../../docs/battery-node.md) only. Not tried on a board |
| `room-sensor-01a` | `esp32c6` | For battery nodes only: [`src/pcb/room-sensor-01a`](../../pcb/room-sensor-01a/README.md), which has not been built |
| `esp32-s31-coreboard` | `esp32s31` | placeholder, pins not checked against the board |
| `nodemcu-esp12e` | `esp8266` | LED, `adc0` and network tried on a board, the other pins not |
| `lolin-d1-mini` | `esp8266` | not tried on a board |
| `lanot-pcb-rev-c` | `esp8266` | A NodeMCU in the lanot carrier board, `src/pcb/board-01c.fzz`. Not tried on a board |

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

On ESP8266, with the names on the boards:

| Pin | `nodemcu-esp12e`, `lolin-d1-mini` | `lanot-pcb-rev-c` |
|---|---|---|
| `i2c0.sda`, `i2c0.scl` | 4 (D2), 5 (D1) | 4 (D2), **0** (D3) |
| `dht0` | 12 (D6) | 12 (D6) |
| `ow0` | 13 (D7) | 5 (D1) |
| `np0` | 14 (D5) | **2** (D4) |
| `spi0.sck`, `spi0.mosi`, `spi0.cs` | 14, 13, 16 (D5, D7, D0) | 14, 13, **15** (D5, D7, D8) |
| `led0` | 2 (D4), on the board, on when low | the same pin, so either this or `np0` |
| `adc0` | A0, 0 to about 3.2 V because of a divider on the board | the same |

The chip has so few that the MAX7219 shares pins with `ow0` and `np0` on the first two. A configuration that uses one GPIO under two
names gets an error for the second module; the [ESP8266 README](../esp8266/README.md#choices) lists the choices. The bold
ones are strapping pins, and what must not be connected to them at reset is in the profile. The carrier board has no pull-ups
for I2C, 1-Wire or DHT.

Battery nodes have other names, because their sensors have to be on the pins that can wake the chip, GPIO 0 to 7:

| Pin | Used for | `xiao-esp32c6` | `room-sensor-01a` |
|---|---|---|---|
| `door0`, `pir0`, `switch0` | The sensors; high is closed, motion, pressed | 0, 1, 2 (D0, D1, D2) | 0, 1, 2 |
| `battery0` | The battery through a divider | 6, a pad on the back | 3 |
| `aux0`, `led0` | Not used by the firmware yet | | 4, 5 |
| `i2c0.sda`, `i2c0.scl` | I2C | 22, 23 (D4, D5) | 6, 7 |
| `antenna.enable`, `antenna.select` | Both are set low before the radio starts, for the antenna on the board. A profile without them has no antenna switch | 3, 14 | none |

`i2c1.sda` and `i2c1.scl` make a second bus on ESP32 and ESP32-S31. ESP32-C6 has one I2C controller.
