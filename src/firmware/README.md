# C/C++ firmware

ESP-IDF v6.1.1 firmware for `esp32`, `esp32c6` and `esp32s31`. The plan and the decisions behind it are in
[docs/cpp-firmware-plan.md](../../docs/cpp-firmware-plan.md).

| Path | Content |
|---|---|
| `components/` | Shared components. ESP-IDF picks up every component placed here. |
| `devices/<name>/` | One device: `main/`, `sdkconfig.defaults` and `partitions.csv` |
| `boards/` | Board profiles (placeholder) |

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

`-DLANOT_DEVICE=<name>` selects another device than `nodetest`. After changing `sdkconfig.defaults`, delete the build
folder: ESP-IDF only applies the defaults when `sdkconfig` does not exist yet.
