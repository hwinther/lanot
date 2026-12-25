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

## Used by the firmware itself

`lanot/lanot_drivers.h` also has functions for [prometheus_local_events](../prometheus_local_events/README.md): a picture
and several texts on the SSD1306 at once, and reading a DS18x20 in two halves, so that nobody has to wait while it measures.

An SSD1306 that did not answer is set up again the next time something is written to it.

## Different from the MicroPython version

- DHT: a wrong checksum counts as `timeout`, and the last good values stay. Python raises an exception, which gives no
  answer and leaves the wrong values. `Dht22` always shows one decimal, where Python can show rounding errors.
- DS1307 refuses an impossible date or time, and years outside 2000 to 2099. Python writes them to the clock.
- NeoPixel refuses a negative `pixel`. In Python, -1 is the last LED. The LEDs are switched off at the start.
- ADS1115 measures at 128 samples per second instead of 8, so four channels take about 40 ms instead of half a second.
- SSD1306 gets its commands in one transfer instead of one by one, and no empty picture before the first one.
- The Nano refuses pins and values outside 0 to 255. Python sends them.
- The other arguments that are out of range or not a number give no answer in either version.
- The font has the same size but is not the same. A letter outside ASCII becomes one box for each of its bytes.

## Small chips

- `LANOT_DS18X20_MAX_DEVICES`, `LANOT_NEOPIXEL_MAX_COUNT` and `LANOT_MAX7219_MAX_COUNT` can be set as compile definitions,
  see `src/driver.h`. Memory for displays and LEDs is on the heap and follows the configuration: 1 kB for a display of
  128 by 64, 3 bytes for each LED. A DHT needs 192 bytes of stack for the pulses, which cannot be less.
- Numbers with decimals are written with integers, by `driver_format_fixed`. `Dht22.temperature` and `humidity` use
  `lanot_reply_float`. BMP280 needs `pow` for the altitude.
- `printf` is used with `%d`, `%02d`, `%x`, `%02x`, `%s` and `%c` only, and never with `l` or floating point.

## Tested

All on fake devices, in `src/firmware/test`. No driver has been used with a real one.

- `golden_drivers_test.cpp` compares answers, and what the devices were told, with `golden/drivers.txt`. That file comes
  from `dump_drivers.py`, which runs the Python drivers on fake devices of its own. The differences are listed in the
  test. Left out: BMP280, whose Python library is not in the repository; arguments for the Nano; the temperature of
  `Dht22`; and checksum errors from a DS18x20.
- `golden_test.cpp` compares names, prefixes and URLs.
- `drivers_test.cpp` has the rest: devices that are missing or come and go, and values from the datasheets.
