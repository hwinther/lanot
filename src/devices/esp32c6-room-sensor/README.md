# esp32c6-room-sensor

> **Moved.** This firmware now lives in [`src/firmware`](../../firmware/README.md#a-battery-node) as the device
> `room-sensor`, with the same messages and behaviour and a configuration file instead of menuconfig. See
> [docs/battery-node.md](../../../docs/battery-node.md). The code here is not developed further.

Battery powered room sensor (door switch, PIR, light switch) for ESP32-C6,
written against ESP-IDF. It replaces the MicroPython `esp32-room-*` devices
and talks to the same `esp32-espnow-bridge`, using the same
`<room>_<source>_<state>` messages.

Status: builds cleanly against ESP-IDF v6.1.1 in every configuration, and
the sensor state machines pass their PC test. Not yet run on hardware.

This is a standalone ESP-IDF project in C, written before the C++ firmware in
[`src/firmware`](../../firmware/README.md) had a battery tier. It is kept as the
starting point for that work: `main/sensor_logic.c` has no ESP-IDF dependencies
and can move over as it is.

## Features

- **Deep sleep with a wake level per pin.** Each sensor pin wakes the chip
  only at the level its state machine is waiting for, so a sensor that holds
  its output costs nothing while it does.
- **Motion with a hold time.** A PIR retriggers every few seconds while
  someone moves. `infra_on` is sent at the first motion, and the PIR is then
  ignored for `ROOM_SENSOR_PIR_HOLD_S`. `infra_off` is sent once it has
  stayed quiet, between one and two hold times after the last motion.
  Continued motion costs short wake-ups without radio, and no messages.
- **Push button.** Each press flips between `switch_on` and `switch_off`:
  one transmission per press, none on release. Let Home Assistant toggle the
  light on any change. A switch that holds its state (rocker, touch module
  in toggle mode) is supported by turning off `ROOM_SENSOR_SWITCH_BUTTON`.
- **Same message format as before.** `office_door_open`, `office_infra_on`
  and so on over ESP-NOW, so the bridge needs no changes.
- **No lost states.** A state counts as delivered only when the bridge
  acknowledges it. Anything unacknowledged is resent later. Wake-up is level
  triggered, so a pin that changes while the chip is busy sending wakes it
  again immediately.
- **Backoff when the bridge is away.** After a failed send the sensor waits
  60 seconds before trying again, doubling each time up to the heartbeat
  interval, so an unplugged bridge does not drain the battery.
- **Heartbeat.** A timer wakes the chip every `ROOM_SENSOR_HEARTBEAT_S`
  seconds (default 30 minutes) to resend every state, so Home Assistant
  recovers from anything it missed and can tell the sensor is alive.
- **Battery voltage.** Optional; sent as `<room>_battery_<millivolts>` on
  each heartbeat when `ROOM_SENSOR_BATTERY_GPIO` is set.
- **Channel search.** The bridge sits on whatever channel its access point
  uses. If it stops answering on the remembered channel, the sensor tries
  channels 1-13 and remembers the one that works.

## Wiring (Seeed XIAO ESP32C6 defaults)

| Sensor       | XIAO pin | GPIO | High means |
|--------------|----------|------|------------|
| Door switch  | D0       | 0    | closed     |
| PIR          | D1       | 1    | motion     |
| Light switch | D2       | 2    | on         |

Only GPIO 0-7 can wake the C6 from deep sleep. On the XIAO, D0-D2 are the
only ones on the headers; GPIO 4-7 are pads on the back.

Switches go between the pin and 3V3. The internal pull-downs are enabled by
default for bench testing; for battery use turn off
`ROOM_SENSOR_INTERNAL_PULLDOWN` and fit external 1-10 Mohm pull-downs.

The XIAO has no built-in battery measurement. It needs two equal resistors
(e.g. 2 x 1 Mohm) from the battery to an ADC pin (GPIO 0-6). With three
sensors on D0-D2 that means one of the pads on the back (GPIO 4, 5 or 6).

## Configuration

Everything is under "Room sensor" in `idf.py menuconfig`:

| Setting | Default | Meaning |
|---|---|---|
| `ROOM_SENSOR_ROOM` | `office` | First part of every message. No underscores |
| `ROOM_SENSOR_PEER_MAC` | `30:AE:A4:1C:B5:8C` | MAC address of the ESP-NOW bridge |
| `ROOM_SENSOR_CHANNEL` | 1 | First channel to try |
| `ROOM_SENSOR_DOOR_GPIO` / `PIR_GPIO` / `SWITCH_GPIO` | 0 / 1 / 2 | Sensor pins, -1 to disable |
| `ROOM_SENSOR_PIR_HOLD_S` | 60 | Motion hold time; 0 reports the raw PIR level |
| `ROOM_SENSOR_SWITCH_BUTTON` | on | Switch is a momentary push button |
| `ROOM_SENSOR_INTERNAL_PULLDOWN` | on | Internal pull-downs (bench use) |
| `ROOM_SENSOR_HEARTBEAT_S` | 1800 | Seconds between heartbeats |
| `ROOM_SENSOR_BATTERY_GPIO` | -1 | ADC pin for battery voltage, -1 to disable |
| `ROOM_SENSOR_BATTERY_DIVIDER_PERMILLE` | 2000 | Divider ratio x1000 |
| `ROOM_SENSOR_XIAO_ANTENNA` | on | Select the XIAO's onboard antenna |
| `ROOM_SENSOR_PRE_SLEEP_DELAY_MS` | 0 | Stay awake before sleeping (debug) |

## Build shell

ESP-IDF v6.1.1 is installed in `H:\Espressif\frameworks\esp-idf-v6.1.1`,
with tools for ESP32-C6 only. Open a build shell in PowerShell with:

```powershell
$env:IDF_TOOLS_PATH = 'H:\Espressif'
. H:\Espressif\frameworks\esp-idf-v6.1.1\export.ps1
cd O:\lanot\src\devices\esp32c6-room-sensor
```

The install scripts refuse to run from Git Bash; use PowerShell.

## Build and flash

    idf.py build
    idf.py menuconfig
    idf.py -p COMx flash monitor

The USB port disappears while the chip sleeps. To flash a sleeping board,
hold BOOT while plugging in USB (or hold BOOT and tap RESET). Setting
`ROOM_SENSOR_PRE_SLEEP_DELAY_MS` to a few thousand keeps it awake long enough
to read the log.

## Testing the sensor logic on a PC

The state machines in `main/sensor_logic.c` have no ESP-IDF dependencies.
From the `test` directory, with a gcc that has standard headers (for
example `H:\msys64\ucrt64\bin` first in `PATH`):

    gcc -Wall -Wextra -I../main test_sensor_logic.c ../main/sensor_logic.c -o test_sensor_logic
    ./test_sensor_logic

## Installing tools for another chip

The system Python 3.11.0 has an outdated root certificate store, so tool
downloads fail with `CERTIFICATE_VERIFY_FAILED`. Use the ESP-IDF Python
environment and its certificate bundle instead:

```powershell
$env:IDF_TOOLS_PATH = 'H:\Espressif'
$py = 'H:\Espressif\python_env\idf6.1_py3.11_env\Scripts\python.exe'
$env:SSL_CERT_FILE = (& $py -c "import certifi; print(certifi.where())")
cd H:\Espressif\frameworks\esp-idf-v6.1.1
& $py tools\idf_tools.py install --targets esp32h2
```
