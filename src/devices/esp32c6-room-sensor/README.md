# esp32c6-room-sensor

The first firmware of the battery powered room sensor was here, a standalone ESP-IDF project in C. It now lives in the C++
firmware, with the same messages and a configuration file instead of menuconfig:

- [`src/firmware/devices/room-sensor`](../../firmware/devices/room-sensor/): the device, with an example configuration for each board
- [`src/firmware/components/prometheus_battery`](../../firmware/components/prometheus_battery/README.md): the code, the state
  machines of the sensors included
- [`docs/battery-node.md`](../../../docs/battery-node.md): what it is for, connecting the sensors, and flashing

What is left here are the owner's notes from November 2026: [`HANDOVER.md`](HANDOVER.md), and the shopping list
[`handleliste.md`](handleliste.md) (in Norwegian). They are kept as they were written, so the paths and settings in them are the old
ones.

## Old and new settings

| In menuconfig | In the configuration file |
|---|---|
| `ROOM_SENSOR_ROOM` | `room`, without a default |
| `ROOM_SENSOR_HEARTBEAT_S` | `heartbeat` |
| `ROOM_SENSOR_INTERNAL_PULLDOWN` | `pull_down`. Was on, is off unless it is set |
| `ROOM_SENSOR_PRE_SLEEP_DELAY_MS` | `awake` |
| `ROOM_SENSOR_PEER_MAC` | `address` in `[Bridge bridge]`, without a default |
| `ROOM_SENSOR_CHANNEL` | `channel` in `[Bridge bridge]` |
| `ROOM_SENSOR_DOOR_GPIO` | `pin` in `[Contact door]` |
| `ROOM_SENSOR_PIR_GPIO` | `pin` in `[Motion infra]` |
| `ROOM_SENSOR_PIR_HOLD_S` | `hold` in `[Motion infra]` |
| `ROOM_SENSOR_SWITCH_GPIO` | `pin` in `[Switch switch]` |
| `ROOM_SENSOR_SWITCH_BUTTON` | `mode` in `[Switch switch]`: `button` or `level` |
| `ROOM_SENSOR_BATTERY_GPIO` | `pin` in `[Battery battery]` |
| `ROOM_SENSOR_BATTERY_DIVIDER_PERMILLE` | `divider` in `[Battery battery]` |
| `ROOM_SENSOR_XIAO_ANTENNA` | `antenna.enable` and `antenna.select` in the board profile |

A sensor that is not connected, `-1` before, is a section that is left out or has `enabled = false`.
