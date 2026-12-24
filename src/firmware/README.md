# C/C++ firmware

ESP-IDF v6.1.1 firmware for `esp32`, `esp32c6` and `esp32s31`. The plan and the decisions behind it are in
[docs/cpp-firmware-plan.md](../../docs/cpp-firmware-plan.md).

| Path | Content |
|---|---|
| `components/` | Shared components. ESP-IDF picks up every component placed here. |
| `devices/<name>/` | One device: `main/`, `sdkconfig.defaults`, `partitions.csv`, and `<name>.conf` with the modules it runs |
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

## Trying commands

The firmware takes the commands of the MicroPython version on the serial console (`idf.py monitor`, or any terminal at
115200 baud). Arguments come after a space:

```
cap
ar b0 b1 bv
bv value=true
True
```

More in [prometheus_platform_idf](components/prometheus_platform_idf/README.md).
