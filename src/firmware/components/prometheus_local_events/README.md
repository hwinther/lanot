# prometheus_local_events

Shows the sensor values on an SSD1306 now and then: `LocalEvents` in `src/core/prometheus/server/localevents.py`.

| Header | Content |
|---|---|
| `prometheus/local_events.hpp` | What to show and when, without FreeRTOS |
| `prometheus/local_events_task.hpp` | The task that runs it, for ESP-IDF |

```
[LocalEvents events]
interval = 300
setup = true
```

`interval` is in seconds, from 5 to 86400, and 300 when it is left out, as in the Python version. Without the section, or
with `enabled = false`, there is no task. The section adds no node, so clients do not see it.

## What it shows

| Line | Text | From |
|---|---|---|
| 0 | `eCO2 ppm 400` | `Ccs811` |
| 10 | `TVOC ppb 7` | `Ccs811` |
| 20 | `temp 25.08` | `Bmp280` |
| 30 | `pres 100656` | `Bmp280` |
| 40 | `alt 55  18:33:35` | `Bmp280`, `DS1307` |
| 50 | `23C 40% 25.0625` | `Dht11` or `Dht22`, the first thermometer of `Ds18x20` |

The version is shown for 3 seconds at the start, and as long as there is nothing else to show. A text from a client (`sst`)
stays until the next update.

- A device that is not connected leaves its place empty. After `rescan` has added or removed something, the display is
  updated within a second or two.
- A gas sensor or DHT that does not answer gets a second chance after 2 seconds, because they do not answer when somebody
  else has just asked.
- A display that stops answering is logged once. It is set up again when it answers, without `rescan`. If it loses power
  between two updates nobody notices, and it stays dark until a reset.
- `die` stops the servers and not this, as with the serial console.

## The setup network

While the setup network of the device is open, the display shows how to join it, and no sensor values:

| Line | Text |
|---|---|
| 0 | `WiFi setup:` |
| 10, 20 | The name, on two lines when it is longer than 16 characters |
| 30, 40 | `Password:` and the password |
| 50 | `192.168.4.1:8080`, the address to open after joining |

- It is there within a second or two, or 5 seconds when an update is under way. A text from a client is replaced after at
  most 10 seconds.
- When the setup network closes, or a device has got onto a network with the credentials it was given, the version
  replaces the password within about a second, and then come the sensor values. If the display does not answer at that
  moment, this is tried again until it does.
- `setup = false` turns it off. The password is then only on the serial console, where it always is. **Everyone who can see
  the display can join the setup network** and give the device another network. It opens when the device has no
  credentials, or when they fail five times after a restart, so also when the access point is off.
- No command answers with what is on the display, and the password is not logged.
- It is made for 128 by 64 pixels. A smaller display cuts off the lines that do not fit, and the password with them.
- Without a display, or without the section `LocalEvents`, nothing happens.

The application says where the text comes from (`SetupSource`), so this component does not know the network.

## The core lock

Servers and console wait while another task holds the lock. So an update is cut into steps: each takes the lock, uses one
device, and lets go for at least a tick. No step keeps a pointer to a node, since `rescan` may run between any two.

| Who holds the lock | Longest time |
|---|---|
| An update: the picture to the display, or a DHT | 23 ms |
| An update with all buses held low, until the timeouts of the core | 68 ms |
| The command `sv`, for comparison | 764 ms |

These times come from the time on the wire in `test/timed_hal.hpp`, not from a board. The thermometers get their 750 ms
without the lock. The command `sv` still holds it all the time, as every command does.

The task has a lower priority than the servers and is not watched by the task watchdog: while a client sends many slow
commands it may wait for longer than the watchdog allows. If it hangs with the lock, the server task hangs too, and that
one is watched.

## Different from the Python version

- The time is to the right of the altitude. In Python it is written on top of it.
- Altitude in whole metres, and pressure without decimals, so that they fit.
- Only the first thermometer. Python writes them all, and the display ends after the first.
- A display that is connected later is used at once, not after up to 5 minutes.
