# MicroPython driver libraries

The libraries that the drivers in `src/core/prometheus` use on a real device, unchanged except for the line endings of
`CCS811.py`. `dump_drivers.py` runs them on fake buses, and the C drivers have to give the same answers. They are only
used by the tests and are not part of any firmware.

| File | Source | Commit | License |
|---|---|---|---|
| `ssd1306.py` | https://github.com/micropython/micropython-lib `micropython/drivers/display/ssd1306` | `4d2dd77e6f4aafcebecbe62228d3004a57ccc450` | MIT, from the LICENSE file of the repository |
| `dht.py` | same, `micropython/drivers/sensor/dht` | same | MIT, Damien P. George |
| `ds18x20.py` | same, `micropython/drivers/sensor/ds18x20` | same | MIT, Damien P. George |
| `onewire.py` | same, `micropython/drivers/bus/onewire` | same | MIT, Damien P. George |
| `neopixel.py` | same, `micropython/drivers/led/neopixel` | same | MIT, Damien P. George and Jim Mussared |
| `ads1x15.py` | https://github.com/hwinther/ads1x15 | `8981f67137cdb01044c080863c653a7d7e7c87f6` | MIT, Radomir Dopieralski and Robert Hammelrath |
| `max7219.py` | https://github.com/hwinther/micropython-max7219 | `22195dcc56dc4e305848573946cdae68b9dd34dc` | MIT, Mike Causer |
| `ds1307.py` | https://github.com/hwinther/micropython-tinyrtc-i2c | `8c9904a7d36e87467637f641e5f6438464076462` | MIT, Mike Causer |
| `CCS811.py` | https://github.com/hwinther/CCS811 | `4f54492d421e1e6d277a1b62280825ed3efca343` | Public domain, stated in the file |

They are copies because the submodules in `tools/` have SSH addresses and are not checked out in CI. The last four are the
commits that those submodules point to. `tools/hdc1080/hdc1080.py` is used from where it is.

`bmp280.py` is missing: this repository does not say which one the MicroPython version uses, so BMP280 is not compared.
