# Board profiles

A board profile maps logical pin names to the GPIOs of one board or adapter, so that drivers and device configurations
never name a GPIO directly. One profile is built into the image, and its name shows up in `uname`.

| Profile | Chip | State |
|---|---|---|
| `nodemcu-32s` | `esp32` | LED and ADC only |
| `esp32-c6-devkitc-1` | `esp32c6` | placeholder |
| `esp32-s31-coreboard` | `esp32s31` | placeholder |

Each chip has a default; `-DLANOT_BOARD=<name>` selects another one. The format is described at `BoardProfile` in
`components/prometheus_core/include/prometheus/config.hpp`.

The pins for I2C, onewire, SPI, NeoPixel and DHT come with the breadboard pin map in phase 6 of
[the firmware plan](../../../docs/cpp-firmware-plan.md).
