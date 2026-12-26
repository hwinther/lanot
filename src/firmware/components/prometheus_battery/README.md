# prometheus_battery

Sensor nodes that sleep on a battery and report to the ESP-NOW bridge. Used by the device
[`room-sensor`](../../devices/room-sensor/), on ESP32-C6. What it is for, what it does for power and how a node is updated is in [docs/battery-node.md](../../../../docs/battery-node.md).

| File | Content |
|---|---|
| `lanot/sensor_logic.h`, `src/sensor_logic.c` | The state machines: contact, motion, button. Plain C, moved here from `src/devices/esp32c6-room-sensor` |
| `prometheus/battery_config.hpp` | Reads the configuration and refuses what cannot work |
| `prometheus/battery_node.hpp` | What happens at each wake-up: what to send, when to give up, what to wake up for |
| `prometheus/climate.hpp` | Temperature and humidity from the HDC1080 driver |
| `prometheus/node_protocol.hpp` | The question to the bridge and its answer, with their MACs. Both ends: [prometheus_bridge](../prometheus_bridge/README.md) uses it too |
| `prometheus/node_updater.hpp` | When to stay awake for an update, and whether a new image is kept |
| `prometheus/low_power_hal.hpp`, `prometheus/update_hal.hpp` | What the chip has to do. Interfaces, so that the rest is tested without one |
| `prometheus/low_power_idf.hpp`, `prometheus/node_update_idf.hpp` | The same on ESP-IDF, for ESP32-C6. The only files that need ESP-IDF |

## Configuration

A file like the one of `nodetest`, built into the image or [stored on the node](../../../../docs/battery-node.md#preparing-a-node). The stored
one is used when the one in the image cannot be, which is the case for the examples. There is one for each board in
`devices/room-sensor/`.

```ini
device = room-sensor
room = office

[Bridge bridge]
address = 02:00:00:00:00:01

[Contact door]
pin = door0
```

The name of a sensor section is the middle part of its messages: `[Contact window]` sends `office_window_open`. There can be
several of a kind, up to 8 sensors. Room and section names have letters, digits and `-`. An underscore is refused, since the bridge
splits messages on it. `enabled = false` turns a section off.

| Section | Key | Default | Meaning | Was, in menuconfig |
|---|---|---|---|---|
| (top) | `room` | none | First part of every message | `ROOM_SENSOR_ROOM` |
| | `heartbeat` | 1800 | Seconds between two reports of everything, 10 to 86400 | `ROOM_SENSOR_HEARTBEAT_S` |
| | `pull_down` | `false` | Use the pull-downs in the chip. For a breadboard: a closed switch leaks about 70 uA through one | `ROOM_SENSOR_INTERNAL_PULLDOWN` (was on) |
| | `awake` | 0 | Milliseconds to stay awake before each sleep, up to 60000. Over 0, it also turns the log on | `ROOM_SENSOR_PRE_SLEEP_DELAY_MS` |
| `[Bridge bridge]` | `address` | none | MAC address of the bridge | `ROOM_SENSOR_PEER_MAC` |
| | `channel` | 1 | The first channel to try, 1 to 13 | `ROOM_SENSOR_CHANNEL` |
| `[Contact door]` | `pin` | none | High is `closed`, low is `open` | `ROOM_SENSOR_DOOR_GPIO` |
| `[Motion infra]` | `pin` | none | High is motion, `on` | `ROOM_SENSOR_PIR_GPIO` |
| | `hold` | 60 | Seconds that motion is ignored after `on`, up to 3600. 0 reports the level of the pin | `ROOM_SENSOR_PIR_HOLD_S` |
| `[Switch switch]` | `pin` | none | High is pressed | `ROOM_SENSOR_SWITCH_GPIO` |
| | `mode` | `button` | `button`: each press changes between `on` and `off`. `level`: follows the pin, for a switch that stays | `ROOM_SENSOR_SWITCH_BUTTON` |
| `[Battery battery]` | `pin` | none | Millivolts, with each heartbeat | `ROOM_SENSOR_BATTERY_GPIO` |
| | `divider` | 2000 | Battery voltage divided by pin voltage, times 1000 | `ROOM_SENSOR_BATTERY_DIVIDER_PERMILLE` |
| `[Ota ota]` | `url` | none | Where updates come from, `https://` only. `{board}` and `{target}` are replaced. Without this section the node never asks for one | new |
| | `listen` | 50 | Milliseconds to wait for the answer of the bridge, 5 to 1000 | new |
| | `pause` | 86400 | Seconds between two attempts to update, 60 to 2592000. Doubles when the same version fails again | new |
| | `min_battery` | 3600 | Millivolts, no update below that. 0 switches the check off, and is needed without `[Battery]` | new |
| | `allow_unsigned_images` | `false` | Update also with a firmware that has no public key | new |
| `[Hdc1080 hdc1080]` | `addr`, `hz` | 0x40, 400000 | `temperature` and `humidity`, with each heartbeat. On `i2c0` | new |
| Board profile | `antenna.enable`, `antenna.select` | none | An antenna switch, both pins low | `ROOM_SENSOR_XIAO_ANTENNA` |

`pin` is a name from the board profile, or `gpio4` for a number.

Refused at the start, with the reason in the log: a sensor on a pin that cannot wake the chip (only GPIO 0 to 7 can on ESP32-C6), a
battery on a pin without ADC (GPIO 0 to 6 have it), one GPIO used twice, the antenna switch and I2C included, an address that is
the placeholder or a group, a section of an unknown kind or with the name `firmware`, and nothing to report. A misspelt key is not noticed.

## Behaviour

- **A state counts as delivered when the bridge has acknowledged it.** Until then it is sent again. When only the acknowledgement was lost,
  the bridge gets the message twice.
- **Pins are armed before anything is sent.** The wake-up is by level, so a pin that changed meanwhile wakes the chip again at once.
  A change that is undone while the node is awake is not seen, such as a very short tap during a transmission.
- **After a failure nothing is sent for 60 seconds**, then twice as long, up to the heartbeat. Changes during that time are kept and
  sent afterwards, the latest state only.
- **The bridge is looked for on the other channels** when it has not answered three times, and the channel that works is remembered
  during sleep.
- **The heartbeat sends everything**, and the version as `office_firmware_v1.2.3`. So Home Assistant recovers from what it missed and can
  tell that the node is alive. What does not arrive stays due, battery and climate included.
- **After a heartbeat the node may ask for an update** and stay awake for it, see
  [Updating a node that sleeps](../../../../docs/battery-node.md#updating-a-node-that-sleeps).
- **Motion:** `on` at the first motion. The pin is ignored for the hold time and then watched for as long again, so `off` comes one to
  two hold times after the last motion. A PIR triggers again every few seconds while someone moves, and waking up for each of them
  would drain the battery. With the hold time, motion that goes on costs short wake-ups without radio.
- **Button:** one message per press, none on release. Since `on` and `off` take turns, let Home Assistant toggle the light on any
  change. A rocker switch, or a touch module in toggle mode, holds its state and takes `mode = level`.
- After power-on and every reset everything is sent once, and a button starts as `off`.

Different from the C project that this comes from: a battery message that does not arrive also leads to a backoff, and is sent again
with the next attempt instead of at the next heartbeat. A heartbeat that becomes due during a backoff waits for it instead of waking
the chip for nothing. The battery is measured before the radio starts. A radio that does not start is a failed message and not a
crash. After a crash or a supply voltage that was too low, the first message waits a minute.

## Tests

`battery_test.cpp` and `sensor_logic_test.c` in `src/firmware/test`, with the rest of the host tests. The first one plays a room
with a clock, pins that change and a bridge that can be away, on another channel or impossible to hear, and starts the node anew for
each wake-up with nothing but the retained state. It also reads the examples and the board profiles.

`node_update_test.cpp` does the same for updates: a bridge that signs with OpenSSL, false and repeated answers, two slots with a
bootloader that goes back, and a power cut at every step. The node of that test is in `fake_node.hpp`, and `bridge_test.cpp` has it talk to the real bridge.

`low_power_idf.cpp` and `node_update_idf.cpp` are only compiled. **Nothing in them has run on a chip.**
