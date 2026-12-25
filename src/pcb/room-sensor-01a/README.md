# lanot room sensor 01a (draft)

Battery powered ESP32-C6 board for the
[`room-sensor`](../../../docs/battery-node.md) firmware: one per
room, asleep nearly all the time. 60 x 55 mm, two layers.

**Status: first draft.** It passes KiCad 10.0.8 ERC and DRC with 0 violations,
0 unconnected items and 0 schematic parity issues. Nobody has reviewed it, it
has not been built, and several choices below wait for measurements on a
XIAO ESP32C6 on a breadboard. Do not order it as it is.

![Top](images/room-sensor-01a-top.png)

## What is on it

| Block | Parts | Notes |
|---|---|---|
| Controller | U1 ESP32-C6-MINI-1 | The only C6 module in KiCad's library. Antenna at the top edge, no copper under it |
| Battery | J1 JST-PH, Q1 AO3401A | One Li-ion cell. Q1 protects against a reversed plug. No charger on the board |
| Regulator | U2 MCP1700-3302E (TO-92), C1, C2, C3 100 uF | About 2 uA quiescent, 250 mA max |
| Battery voltage | R1, R2 2 x 1M, C5 | To GPIO3, about 2 uA |
| Reset and flashing | SW1, SW2, R3, C6, R4, J2 | 3.3 V USB-UART adapter on J2. Hold BOOT, tap RESET |
| Door | J3, R5 1M, C7 | Reed switch between the pin and 3V3 |
| PIR | J4, R6 1M | AM312: 3V3, OUT, GND |
| Switch | J5, R7 1M, C8, SW3, R8 330k, D1 | Button and find-the-switch LED, on the board and on J5 |
| Aux | J6, R9 1M | Spare input that can wake the chip |
| I2C | J7, J8, R10, R11 4k7 | Same pin order as board 02a: 3V3, GND, SCL, SDA |
| Ext | J9 | GPIO18-21, cannot wake the chip |

## Pins

Only GPIO 0-7 can wake the C6 from deep sleep, and GPIO 0-6 are ADC1. The
names are those in the board profile
[`room-sensor-01a`](../../firmware/boards/room-sensor-01a.conf).

| GPIO | Net | Use | Name in the firmware |
|---|---|---|---|
| 0 | DOOR | Door switch, high = closed | `door0`, in `[Contact door]` |
| 1 | PIR | PIR, high = motion | `pir0`, in `[Motion infra]` |
| 2 | SW | Light switch, high = pressed | `switch0`, in `[Switch switch]` |
| 3 | VBAT_SENSE | Battery / 2 | `battery0`, in `[Battery battery]` |
| 4 | AUX | Spare wake input | `aux0`, not used yet |
| 5 | LED | Find-the-switch LED through 330k | `led0`, not implemented yet |
| 6, 7 | SDA, SCL | I2C (also the LP core's I2C pins) | `i2c0.sda`, `i2c0.scl`, in `[Hdc1080 hdc1080]` |
| 8 | IO8 | Strapping pin, pulled up | |
| 9 | BOOT | Strapping pin, BOOT button | |
| 16, 17 | TX, RX | UART0 on J2 | |
| 18-21 | IO18-IO21 | J9 | |

Build with `-DLANOT_BOARD=room-sensor-01a` and a copy of
[`room-sensor.room-sensor-01a.conf`](../../firmware/devices/room-sensor/room-sensor.room-sensor-01a.conf).
What differs from the XIAO ESP32C6: the battery is measured (`[Battery battery]`
is on), `pull_down = false` because the board has 1M pull-downs, and the board
profile has no `antenna.enable` and `antenna.select`. On a XIAO, those drive
GPIO3 low, which is the battery divider here.

## Open questions

These were written from memory and not checked against a datasheet:

1. **Regulator current.** The C6 is expected to draw well over 250 mA in
   transmit peaks at full power. C3 covers short peaks, but this needs a
   measurement. HT7833 (500 mA, about 4 uA) is believed to share the TO-92
   pin order (GND, VIN, VOUT); check both pin orders before fitting.
2. **Q1 pin order.** The footprint assumes SOT-23 pin 1 gate, 2 source,
   3 drain.
3. **Strapping pins.** GPIO8 high and GPIO9 low at reset for download mode;
   GPIO4, 5 and 15 are also sampled at reset. Check that a pressed button or
   a sensor on AUX at power-up cannot block booting.
4. **C3 leakage.** An aluminium electrolytic can leak several uA, a
   noticeable part of a 40 uA budget. Measure, or use a low-leakage type.
5. **J1 polarity.** Pin 1 (marked +) is positive. JST-PH battery leads are
   not standardised.

Design decisions to make after testing:

- **Module.** MINI-1 has its pads under the edge and wants hot air or a hot
  plate. ESP32-C6-WROOM-1 is easier with an iron but needs a footprint that
  KiCad 10 does not ship.
- **Charging.** None on the board; the cell is taken out to charge. A TP4056
  module or a charger IC could be added.
- **USB.** No connector. GPIO12/13 (native USB) are unconnected.
- **Size and connectors.** Through-hole parts and pin sockets keep it easy to
  solder and match the shopping list; the board could be much smaller.
- **Pull-down values.** 1M with 100 nF; the shopping list also has 3.3M.

## Regenerate

The board is generated; do not edit the KiCad files by hand. Edit
`gen/design.py`, close the project in KiCad and run:

    sh gen/build.sh

The scripts are shared with board 02a (`../board-02a/gen/`) and find this
design through `LANOT_DESIGN_DIR`, which `build.sh` sets. It needs KiCad 10
in `H:\KiCad\10.0`, Freerouting and Java. Images:

    kicad-cli pcb render --side top -w 1400 -h 1300 -o images/room-sensor-01a-top.png room-sensor-01a.kicad_pcb
