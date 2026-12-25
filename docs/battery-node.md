# Battery nodes on ESP32-C6

A sensor node that lives on a battery: door contact, motion sensor, light switch, and optionally the battery voltage,
temperature and humidity. It sleeps nearly all the time, wakes up when a pin changes, sends one message to the ESP-NOW bridge
and sleeps again. The firmware is the device `room-sensor` in [`src/firmware`](../src/firmware/README.md#a-battery-node).

**Status: built and tested on a computer, never run on a chip.** Deep sleep, waking up, ESP-NOW and the current draw are not
tried, and no emulator has them. Every figure for power on this page is an estimate. Part 8 of the
[hardware test plan](hardware-test-plan.md) is for that.

It comes from a C project of its own, which was in `src/devices/esp32c6-room-sensor`. The messages are the same, `<room>_<source>_<state>`,
so a node can take the place of a MicroPython `esp32-room-*` device without a change to the bridge.

## Why a device of its own

An always-on node such as `nodetest` starts once and then serves whoever asks. A battery node starts a hundred times a day and
should be asleep again after some tens of milliseconds. Joining a WiFi network alone takes longer than that. So it is another
program, `devices/room-sensor`, and not a mode of `nodetest`.

| Shared with the always-on nodes | Only in the battery node | Not in it |
|---|---|---|
| Format of the configuration and the board profiles, and the parsers (`prometheus_core`) | `prometheus_battery`: what to do at a wake-up, and the state machines of the sensors | Servers on UDP, TCP and HTTP, web page |
| Pins, I2C, log and version (`prometheus_platform_idf`) | `LowPowerHal`: deep sleep, wake-up pins, battery voltage, ESP-NOW | Joining a network, setup network |
| HDC1080 driver (`prometheus_drivers`) | A check that a configuration can work, since a node that sleeps cannot be asked | Commands, console, updates over the network |
| Partition table of ESP32-C6 | | |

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
- **No WiFi association.** ESP-NOW sends one frame and gets one acknowledgement. The calibration of the radio is stored in NVS and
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

This also puts back the state of a new node, as any reset does. On `room-sensor-01a` it is the same with a 3.3 V serial adapter
on J2.

To see the log, set `awake = 5000` in the configuration. The node then stays awake for five seconds before each sleep with the full log
on, which is time enough for a terminal that reconnects by itself, such as `idf.py monitor`. Set it back for use on a battery.

## Proposal: setting up and updating a node that sleeps

A node has no servers and no network, so nobody can send it a new configuration or a new image. Today both are done over USB: the
configuration is compiled in, one image for each node. That is enough for the first nodes. It gets tedious with ten of them on the
walls. These are the ways out. All figures are estimates, except the sizes of the images.

Sizes: `room-sensor` is 794 KiB and `nodetest` for ESP32-C6 is 1149 KiB, without the web page. A slot has 1984 KiB.

| | A. USB only, as now | B. Setup firmware in the other slot | C. Setup mode in the same image | D. The bridge says that an update waits |
|---|---|---|---|---|
| How | Open the node, connect a cable | Hold the button while connecting the battery: the node changes to the other slot, which has the normal always-on firmware with its setup network and page | Hold the button while connecting the battery: the same program starts the setup network, page and updates instead of the sensors | With each heartbeat, the node listens for an answer from the bridge. If it says so, the node joins WiFi and fetches the image |
| Power at a normal wake-up | None | None: the button is only looked at after power-on | Close to none: code in flash is not loaded, and the part that is copied to memory is 120 kB in both images today. To be measured | The radio listens for 20 to 50 ms more per heartbeat, about 0.05 mAh a day, 3 % of the budget |
| Power when used | None | About 100 mA while it is open, 8 mAh for five minutes | The same | 1 to 2 mAh for each update |
| Flash | None | The whole other slot | About 400 to 450 KiB more in each slot, so about 1250 KiB of 1984 | The same as C, since it needs WiFi and the download as well |
| Going back after a bad update | USB | The setup firmware is always there, but nothing goes back by itself | The bootloader goes back, as on the always-on nodes | As C |
| Work | None | Small: change slot, and read the configuration from NVS. The setup firmware itself can only be updated over USB | Medium: the two programs have to share `sdkconfig` and one image | Large: also the bridge, which was not to change, WiFi credentials on every node, and an answer that is authenticated. Anyone nearby could otherwise make the nodes drain their batteries |

**Recommendation: C, in three steps, and A until then.**

1. The node reads its configuration from NVS, and uses the one that is compiled in when there is none. One image then fits every node
   with the same board, and the one from CI becomes usable. The configuration can be written over USB.
2. Setup mode: with the button held at power-on, the node opens the setup network with a page for the room, the bridge and
   the sensors. It closes after five minutes and the node goes to sleep, so a node that ends up there by accident does not empty its
   battery.
3. Updates in setup mode, with `prometheus_ota` as it is, into the other slot. The new image is kept when the bridge has
   acknowledged a message from it. Two things to mind: a change of slot has to end in a restart and not in a sleep, because the
   bootloader does not look at the slots again after a sleep, and a sleep while the image is on trial must not count as a failure.

Why not B: it saves the work of joining the programs, but leaves two images to keep in step and one that is never updated. D is worth a
new look when C is in use and walking around with a ladder is still too much. It builds on C.

On a XIAO, the button is the one on `switch0`. The BOOT button does not work for this: held at power-on, it stops the chip in the
ROM. A node without a button needs another sign, for example a magnet at the door contact within ten seconds after power-on.

## What is missing

- **SHT40 and OPT3001** have no drivers. The heartbeat has a place for them: `ClimateSensor` in `prometheus_battery` reads one
  HDC1080, and a second type needs a driver in `prometheus_drivers` and a section name.
- **The light in the switch** (`led0` on `room-sensor-01a`): an LED that is on during sleep.
- **Channels 12 and 13.** The search tries them, but ESP-IDF may refuse them without a country setting. To be seen on a chip.
