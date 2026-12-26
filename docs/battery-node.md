# Battery nodes on ESP32-C6

A sensor node that lives on a battery: door contact, motion sensor, light switch, and optionally the battery voltage,
temperature and humidity. It sleeps nearly all the time, wakes up when a pin changes, sends one message to the ESP-NOW bridge
and sleeps again. The firmware is the device `room-sensor` in [`src/firmware`](../src/firmware/README.md#a-battery-node).

**Status: built and tested on a computer, never run on a chip.** Deep sleep, waking up, ESP-NOW and the current draw are not
tried, and no emulator has them. Every figure for power on this page is an estimate. Part 8 of the
[hardware test plan](hardware-test-plan.md) is for that.

It comes from a C project of its own, which was in `src/devices/esp32c6-room-sensor`. The messages are the same, `<room>_<source>_<state>`,
so a node can take the place of a MicroPython `esp32-room-*` device without a change to the MicroPython bridge. New is `<room>_firmware_<version>`
with each heartbeat.

## Why a device of its own

An always-on node such as `nodetest` starts once and then serves whoever asks. A battery node starts a hundred times a day and
should be asleep again after some tens of milliseconds. Joining a WiFi network alone takes longer than that. So it is another
program, `devices/room-sensor`, and not a mode of `nodetest`.

| Shared with the always-on nodes | Only in the battery node | Not in it |
|---|---|---|
| Format of the configuration and the board profiles, and the parsers (`prometheus_core`) | `prometheus_battery`: what to do at a wake-up, and the state machines of the sensors | Servers on UDP, TCP and HTTP, web page |
| Pins, I2C, log and version (`prometheus_platform_idf`) | `LowPowerHal`: deep sleep, wake-up pins, battery voltage, ESP-NOW | Setup network |
| HDC1080 driver (`prometheus_drivers`) | A check that a configuration can work, since a node that sleeps cannot be asked | Commands, console |
| Partition table of ESP32-C6, joining a network (`prometheus_net`), fetching an update (`prometheus_ota`) | `NodeUpdater`: when to stay awake for an update, and whether to keep it | |

`LowPowerHal` is an interface beside the `Hal` of the core, not a part of it. The always-on images, ESP8266 included, would
otherwise have to implement functions that they never call.

The [README of the component](../src/firmware/components/prometheus_battery/README.md) has the configuration and the behaviour.

## What is done for power

- **Sleep.** Only the wake-up pins and the timer are on. Each pin is armed for the one level that means news, so a door that stays
  open costs nothing.
- **The radio starts only when there is something to send.** Motion that goes on, a released button and a change during a backoff are
  short wake-ups without it.
- **The first message that does not arrive ends the attempt**, and the next one comes after 60 seconds, then 120, and so on up to the
  heartbeat interval. A bridge without power does not empty the battery.
- **No WiFi association**, except for an update. ESP-NOW sends one frame and gets one acknowledgement. The calibration of the radio is stored in NVS and
  not repeated.
- **Battery and climate are measured before the radio starts**, once per heartbeat.
- **A short start.** The bootloader is silent and does not check the image again after a sleep. The ROM is told to be
  silent as well: its messages are some hundred characters at 115200 baud, tens of milliseconds, each time.
- **No log.** Only errors are written, unless `awake` is set.
- **After a crash or a supply voltage that was too low, the radio stays off for a minute.** An empty battery gives in when the radio
  starts, and the node would go from reset to reset otherwise.
- **A program that hangs** is reset by the watchdog after 5 seconds.
- **A configuration that cannot work** is reported for 30 seconds, and then the node sleeps until it is reset.

Not done, to be decided by measurements: starting the radio without the TCP/IP stack and the event loop, a lower transmit power,
QIO flash mode, and an external 32 kHz crystal.

### Budget, an estimate

From the shopping list in [`handleliste.md`](../src/devices/esp32c6-room-sensor/handleliste.md) (in Norwegian), which is about a
XIAO ESP32C6. From data sheets and other people's measurements; **nothing here was measured on this firmware**.

| Part, asleep | uA |
|---|---|
| XIAO ESP32C6 in deep sleep | 17 |
| AM312 motion sensor | 15 |
| Door contact closed, over 1 Mohm | 3.3 |
| Battery divider, 2 x 1 Mohm | 2 |
| SHT40 and OPT3001 (no drivers yet) | 0.4 |
| Protection circuit in the cell | 1 to 3 |
| **Sum** | **about 40** |

40 uA is about 1 mAh a day. The list expects 1.8 mAh a day with 200 wake-ups, so it counts on about 4 uAh for each of them, and
2.5 to 3 years from a cell of 3000 mAh. That cost of a wake-up is the least certain figure of all, and the one this firmware
decides.

## Connecting the sensors

Contacts and buttons go between the pin and 3V3, and a motion sensor has its output on the pin. High means closed, pressed or motion.

- **Each pin needs a pull-down.** The one in the chip (`pull_down = true`) is handy on a breadboard, but a closed switch leaks about
  70 uA through it, more than everything else together. For a battery, set it to `false` and connect 1 to 10 Mohm from the
  pin to GND.
- **Only GPIO 0 to 7 can wake the chip.** On the headers of a XIAO those are D0, D1 and D2. GPIO 4 to 7 are pads on the back.
- **A XIAO cannot measure its battery by itself.** It takes two equal resistors, such as 2 x 1 Mohm, from the battery to GND, with
  the middle on a pin with ADC (GPIO 0 to 6). With three sensors on D0 to D2, that is a pad on the back.

## Flashing a node that sleeps

The USB port of a XIAO is a part of the chip, so it disappears when the chip sleeps, and `esptool` finds nothing. **Hold BOOT while
plugging in USB**, or hold BOOT and tap RESET, then flash:

```sh
esptool --chip esp32c6 --port <port> write-flash 0x0 room-sensor.bin
```

This also puts back the state of a new node, as any reset does, and erases what is stored on it: the file covers all of the flash up to
the end of the image. On `room-sensor-01a` it is the same with a 3.3 V serial adapter
on J2.

To see the log, set `awake = 5000` in the configuration. The node then stays awake for five seconds before each sleep with the full log
on, which is time enough for a terminal that reconnects by itself, such as `idf.py monitor`. Set it back for use on a battery.

## Updating a node that sleeps

Nobody can reach a node that sleeps, so it asks. With each heartbeat it reports its version and asks the bridge whether an update
waits. If the answer says so, it stays awake, joins WiFi, installs the image with `prometheus_ota` and restarts. The new image is kept
when the bridge has answered it, and given up otherwise.

**Status:** both sides are built, tested on a computer against each other, and compiled. The listening, ESP-NOW receive,
the change from ESP-NOW to WiFi and the download have not run on a chip. Only the [bridge of the C++ firmware](#the-bridge) answers. With the MicroPython
one nothing is updated. All figures for energy and time are estimates.

### On the air

ESP-NOW, text, at most 250 bytes. After the sensor values of a heartbeat come two more messages:

```
office_firmware_v1.2.3
lanot1 ask office xiao-esp32c6 v1.2.3 00112233445566778899aabbccddeeff 2dfb97eebedf882350296e4587adc9a66dde4a5e10148de9a2eb9f77eb95fd9f
```

The bridge answers one of these, at once:

```
lanot1 none 00e991c592b9a1326bf9ce963bf3a765fc9d705911d0813937ae8c115441935f
lanot1 update v1.3.0 f8d1654b716818bd0e7e4f0cdb482122e3e86d53b4dfd83058a20aa7741fa4a1
```

- `ask <room> <board> <version> <nonce> <mac>`. The nonce is 16 random bytes in hex, new for each question. Characters in the
  version and the board other than letters, digits, `.`, `+` and `-` are sent as `-`.
- The MAC is HMAC-SHA-256 with the [device key](command-authentication.md#the-key) over these strings, each written as
  `<length in bytes>:<bytes>,`. The node ID is the MAC address of the node in hex, which the bridge has as the sender:

  | | Signed |
  |---|---|
  | `ask` | `lanot1-node`, `ask`, node ID, room, board, version, nonce |
  | `none` | `lanot1-node`, `none`, node ID, nonce |
  | `update` | `lanot1-node`, `update`, node ID, nonce, version that waits |

  The examples have the test key of [command-authentication.md](command-authentication.md#examples) and the node ID
  `a0b1c2d3e4f5`.
- **The MicroPython bridge keeps working.** It publishes the first message as one more sensor, `firmware`, so the versions are in MQTT
  today. The second has no underscore, so it is an "unknown message format" there: printed and forgotten.
- **A node only asks if it could update:** it has `[Ota]`, a key, and a public key for images or `allow_unsigned_images`.
  Otherwise there is no question and no listening.
- **The window is 50 ms** (`listen`), from the acknowledgement of the question to the first valid answer. The bridge needs a few
  milliseconds: two HMACs and one frame, from a table in its memory. The rest is for its access point, whose traffic uses the same
  radio. It is too short to ask the hub each time. A false message does not end the window, and does not make it longer.
- A missing answer is no failure of the heartbeat, unless the image is on trial.

### States

```mermaid
stateDiagram-v2
    Asleep --> Send: pin or timer
    Send --> Asleep: no heartbeat due, or not delivered
    Send --> Listen: heartbeat delivered
    Listen --> Asleep: no answer, "none", or not allowed now
    Listen --> Join: "update", attempt stored
    Join --> Asleep: 20 s, or no network stored
    Join --> Download: has an address
    Download --> Asleep: refused, failed, or 3 minutes
    Download --> Trial: restart
    Trial --> Asleep: answered, confirmed
    Trial --> OldImage: 6 attempts without an answer, or any reset
    OldImage --> Asleep
```

| Kept in | What | When it is lost |
|---|---|---|
| RTC memory | On trial or not, attempts to reach the bridge on trial, time of the last reset and of the last attempt to update | At every reset |
| NVS `lanot_node/update` | The version that was last tried, and how often in a row | Cleared when an image is confirmed |
| NVS `lanot_node/conf`, `lanot_auth/key`, `lanot_net/station` | Configuration, key, WiFi network | Only by flashing over USB |
| `otadata` | Which slot starts, and whether it is on trial. Belongs to the bootloader | |

The attempt is stored **before** the radio changes to WiFi. A power cut at any point leaves the old image or a confirmed new one, and
counts as an attempt. Only after confirming can the stored attempt be wrong; it then has the running version, and is ignored.

### Who may keep a node awake

Whoever has its key. Without that, anyone in range could empty the battery.

- **The answer is signed for this question.** The nonce makes a recorded answer worthless, the node ID one for another node. No
  counter is needed, so nothing is written to flash. It is the key and the HMAC of the
  [signed commands](command-authentication.md), with another first string, so neither can pass for the other. A battery node takes no
  commands, so whoever has its key can announce updates to it and nothing else.
- **The question is signed too.** It costs less than a millisecond, and the bridge can then trust the version.
- **One attempt a day** (`pause`), whatever the bridge says. After a failure the same version waits 1, 2, 4 and up to 32 days; another
  version waits one day. After a reset the pause starts again, since the clock may have as well.
- **Not below 3.6 V** (`min_battery`), measured in the same heartbeat before the radio starts. A battery that cannot be measured
  counts as low. `[Ota]` without `[Battery]` is refused, unless `min_battery = 0`. This is no attempt, so a new battery helps at once.
- **An attempt ends:** 20 s for joining, 3 minutes for the download, one more for checking it.

What stays possible: jamming, which no signature stops, and messages that keep the receiver busy within the 50 ms.

### WiFi or ESP-NOW for the image

**WiFi, with the TLS update that the always-on nodes have.** The image is 1,079 kB with it, and was 813 kB without.

| | WiFi and TLS | ESP-NOW from the bridge |
|---|---|---|
| Time | 3 s to join, 3 s for TLS, 1,079 kB at 50 kB/s = 22 s, 5 s to check and restart: **about 30 s** | 813 kB in pieces of 230 = 3,530 frames of about 3.5 ms at 1 Mbit/s: **12 s at best**, two to five times that with losses, flash and a bridge that shares its radio |
| Energy at 0.1 A | 30 s = **0.8 mAh** | 0.3 mAh at best, likely 0.7 to 1.7 mAh |
| On the node | A network name and password, 270 kB of flash | A protocol of our own: order, repetition, resuming |
| On the bridge | A few lines | The same protocol, and a place for the image. Two slots fill the 4 MB of an ESP32-C6 |
| Tried | The always-on nodes use it, in an emulator so far | No |

The energy is about the same, so the code decides. ESP-NOW 2.0 has frames of 1,470 bytes, which would help, but not with the code.

The price is a **WiFi password on every node**, readable by whoever takes one from the wall, as on the always-on nodes. A network of
their own for such devices limits that. The node joins networks with WPA2 or WPA3.

**How the password gets there:** for now over USB, see [below](#preparing-a-node). Later from the page of the setup mode. Without one the
node works as before, and an update that waits costs it 2 seconds of radio per attempt.

### Which images are accepted

- **Signed ones.** Decision: a battery node asks for updates only if its firmware has a
  [public key](../src/firmware/components/prometheus_ota/README.md#signing) to check them with. TLS protects the way from the server, not
  the server. A false image that reports as usual would be confirmed, and undoing that takes a ladder and a cable for each node.
  `allow_unsigned_images = true` turns the rule off, for the workbench and until there is a key.
- **For this board.** The [board check](../src/firmware/components/prometheus_ota/README.md#updating) refuses others. It matters
  more here: GPIO3 measures the battery on one board and powers the antenna switch on the other. The check comes after the
  download, so a wrong file costs one attempt a day at most, then fewer. With `{board}` in the `url` it does not happen.
- **For `room-sensor`** and different from the running one. An older version is accepted, to undo a release.
- The URL comes from the configuration, never from the bridge.

**One image fits every node of a board.** The image from CI has only an example configuration. An image like that uses the one stored
in NVS, and a node with a configuration built in stores it before it updates. So no address and no room name has to be published.

### Keeping the new image

- **Confirmed by a signed answer** to its first complete heartbeat, normally a second after the restart. An acknowledgement of the radio
  would prove sending only. The answer also proves receiving and the key, so **an image is kept only if it can ask for the next one**.
  That it can join WiFi is not tested, see [open points](#open-points).
- **Six attempts:** at once and after 1, 2, 4, 8 and 16 more minutes, 31 in all. Then the node goes back by itself. Deep sleep in between
  does not count as a restart: the bootloader goes straight back to the image that slept.
- **Any reset on trial goes back at once**, a crash or a power cut too. That is the bootloader. So an image that crashes gets one
  start, not three.
- **The bridge is away for a day right after an update:** the old image is back after half an hour and works as always. The next attempt
  is a day later. It costs one more download. Waiting longer would keep an image that cannot send for as long.
- **A crash loop** ends with the first crash. After it, as after every crash, the radio stays off for a minute, and the version waits a
  day.

### The bridge

It is the module `NodeBridge` of the C++ firmware, in the device [`bridge`](../src/firmware/devices/bridge/), on a mains node with ESP32, ESP32-C6 or ESP32-S31.
**Its [README](../src/firmware/components/prometheus_bridge/README.md) has the setup, the radio, and what someone in range can do.** In short:

- It keeps the latest value of each room and source, for `/schema/v2`, the page and the clients. It does **not** pass them on to Node-RED or MQTT
  yet, as the MicroPython bridge does, so it does not replace that one for everyday use.
- It has the key of each node, up to 16, entered on its console with `nodekey <node ID> <key>`.
- A signed command, `nw`, sets the version that a board or a room should have.
- It says `update` only when it can expect to confirm the new image: the key is stored, its own image is confirmed, and the node has
  heard it before. So after a restart of the bridge a node hears `none` once.
- A question that is repeated is not answered again.

Two bridges for one node do not work, since it has one address.

**Moving a node to it:** put the MAC address of the bridge under `[Bridge bridge]` of the node (the bridge logs it at the start), and the key of the
node on the bridge. A node without `[Ota]` needs no key.

**The hub** can later compare the version of each node with the published one for its board and have the wanted version set. A node
that keeps its version after `update` has refused or failed; the reason is only in its log.

### What it costs

For comparison: 40 uA asleep, and 1.8 mAh a day in all. Receiving takes 78 mA and sending at 1 Mbit/s 354 mA, from the
[data sheet](https://documentation.espressif.com/esp32-c6_datasheet_en.pdf), 48 heartbeats a day.

| | Each | A day | Of 1.8 mAh |
|---|---|---|---|
| Version, 1 ms sending | 354 mA x 1 ms = 0.1 uAh | 5 uAh | 0.3 % |
| Question, 2 ms sending | 354 mA x 2 ms = 0.2 uAh | 9 uAh | 0.5 % |
| Listening, answer after 10 ms | 78 mA x 10 ms = 0.2 uAh | 10 uAh | 0.6 % |
| Listening, no answer, 50 ms | 78 mA x 50 ms = 1.1 uAh | 52 uAh | 2.9 % |
| **With a bridge that answers** | 0.5 uAh | **24 uAh** | **1.4 %** |
| **With a bridge that does not** | 1.4 uAh | **67 uAh** | **3.7 %** |

| | At 0.1 A | |
|---|---|---|
| An update that works | 30 s | 0.8 mAh, half a day |
| The network is not there | 20 s | 0.6 mAh |
| The most that one attempt can take | 20 + 240 s | 7.2 mAh, four days |
| On trial without a bridge | 6 searches over all channels, 3 s each at most | 0.5 mAh |

That is why the bridge answers `none` too: it shortens the window. At a wake-up, 0.5 kB more is copied to memory than before.

### Preparing a node

The key is made as in [command-authentication.md](command-authentication.md#the-key), a new one for each node. With the name of the network in
the first line of a file and the password in the second, all outside the repository:

```sh
src/firmware/tools/node_nvs.py --conf office.conf --key-file office.key --wifi-file wifi.txt /somewhere/office-nvs.bin
esptool --chip esp32c6 --port <port> write-flash 0x0 room-sensor.bin
esptool --chip esp32c6 --port <port> write-flash 0x11000 /somewhere/office-nvs.bin
```

In this order, since the first file erases what is stored. The tool needs a Python package that is in the image that builds the firmware,
see [the README there](../src/firmware/README.md#a-battery-node). Delete `office-nvs.bin` afterwards: the password is readable in it.

### Next steps

1. Passing values on from the [bridge](#the-bridge) to MQTT. Until then the MicroPython bridge is the one for Home Assistant. Leave `[Ota]` off on nodes that
   report to that one: listening only costs there.
2. **Setup mode:** with the button on `switch0` held at power-on, the node opens the setup network with a page for the room, the bridge, the
   sensors, the key and the WiFi network, and closes it after five minutes. It stores the same things in the same places as `node_nvs.py`.
   It needs the servers and the setup network in the image, about 200 kB more. On a XIAO the BOOT button does not work for this: held
   at power-on, it stops the chip in the ROM. A node without a button needs another sign, for example a magnet at the door contact.
3. The hub, with the version of each node and a button for updates.

### Open points

- **Should a new image also have to join WiFi before it is kept?** One that cannot is updated over USB only. Joining costs 0.1 mAh once. The
  risk is to go back because the access point is off in that minute.
- **The reason why an update failed** could go into the next question.
- **Wi-Fi 6.** With Target Wake Time a station agrees with its access point when to be awake, and stays associated in between, so a node
  could be reached without a bridge. It needs an access point that supports iTWT, and works as a station only
  ([example in ESP-IDF](https://github.com/espressif/esp-idf/tree/master/examples/wifi/itwt)). The example lists modem sleep as supported and
  light sleep as planned. Deep sleep
  [ends the connection](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c6/api-guides/low-power-mode/low-power-mode-wifi.html). For
  ordinary light sleep with a connection the same guide has 172 uA on average at best, four times what this node takes asleep.
  No figure for TWT was found, so whether it can compete is not known. There is no such access point here now.

## What is missing

- **SHT40 and OPT3001** have no drivers. The heartbeat has a place for them: `ClimateSensor` in `prometheus_battery` reads one
  HDC1080, and a second type needs a driver in `prometheus_drivers` and a section name.
- **The light in the switch** (`led0` on `room-sensor-01a`): an LED that is on during sleep.
- **Channels 12 and 13.** The search tries them, but ESP-IDF may refuse them without a country setting. To be seen on a chip.
