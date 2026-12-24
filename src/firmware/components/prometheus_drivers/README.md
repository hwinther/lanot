# prometheus_drivers

The drivers for what can be connected to nodetest, one file each. They are modules on `lanot/lanot_core.h` and include
nothing from the chip or ESP-IDF. `lanot_drivers_register()` registers them all; the configuration decides which ones
start.

Class names, commands, arguments and answers are those of the MicroPython drivers in `src/core/prometheus`.

| Module | Device | Default address or pin | Options besides `prefix` |
|---|---|---|---|
| `SSD1306` | OLED display | 0x3c | `width` (128), `height` (64) |
| `Dht11`, `Dht22` | Temperature and humidity | | `pin` |
| `Ds18x20` | Thermometers on 1-Wire, up to 8 | | `pin` |
| `DS1307` | Clock | 0x68 | |
| `ADS1115` | Analog input, 4 channels | 0x48 | |
| `Bmp280` | Pressure and temperature | 0x76 | |
| `Hdc1080` | Humidity and temperature | 0x40 | |
| `Ccs811` | Gas sensor | 0x5a | |
| `NanoI2C` | Arduino Nano with its own program | 0x08 | |
| `NeoPixel` | WS2812 LEDs | | `pin`, `count` (1) |
| `MAX7219` | LED matrices | `spi0.sck`, `spi0.mosi`, `spi0.cs` | `sck`, `mosi`, `cs`, `count` (4) |

The I2C drivers also have `bus`, `addr` and `hz`. AT24C32 is missing: the MicroPython version has no commands for it.

## Not connected

A driver that gets no answer from its device returns `LANOT_ERR_NO_RESPONSE`, which is not an error. The command `rescan`
looks again. BMP280, HDC1080 and CCS811 are also asked who they are, because other devices use the same addresses.
Nothing answers from NeoPixel and MAX7219, so they always start, and are off in `nodetest.conf`.

## Different from the MicroPython version

- An argument outside its range, or that is not a number, gives no answer. Python passed most of them on.
- DHT: a wrong checksum counts as `timeout`. `Dht22` always shows one decimal, without rounding errors.
- ADS1115 measures at 128 samples per second instead of 8, so four channels take about 40 ms instead of half a second.
- The font has the same size but is not the same. A letter outside ASCII becomes one box for each of its bytes.

## Small chips

- `LANOT_DS18X20_MAX_DEVICES`, `LANOT_NEOPIXEL_MAX_COUNT` and `LANOT_MAX7219_MAX_COUNT` can be set as compile definitions,
  see `src/driver.h`. Memory for displays and LEDs is on the heap and follows the configuration: 1 kB for a display of
  128 by 64, 3 bytes for each LED. A DHT needs 192 bytes of stack for the pulses, which cannot be less.
- Numbers with decimals are written with integers, by `driver_format_fixed`. `Dht22.temperature` and `humidity` use
  `lanot_reply_float`. BMP280 needs `pow` for the altitude.
- `printf` is used with `%d`, `%02d`, `%x`, `%02x`, `%s` and `%c` only, and never with `l` or floating point.

## Tested

`src/firmware/test/drivers_test.cpp` runs the drivers on fake devices that were written from the datasheets, and
`golden_test.cpp` compares their names, prefixes and URLs with the Python version. The expected answers come from
the datasheets and from reading the Python drivers, not from running them. No driver has been used with a real device.
