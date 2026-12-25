# lanot board 02a

Successor to `board-01c` (the Fritzing ESP8266 motherboard), drawn in KiCad 10.
Same headers in the same pin order, but the NodeMCU is replaced by a Seeed
XIAO ESP32C6 in a socket, and the Arduino Nano and level shifter by a second
XIAO socket for an optional coprocessor.

Status: ERC and DRC pass with no violations, no unconnected pads, and the
board matches the schematic. Not reviewed by a human and not manufactured.

## What is on the board

| Function | Header | XIAO ESP32C6 pin |
|---|---|---|
| ADC | `ADC GND 3V3` | D0 / GPIO0 |
| General I/O (was D0) | `3V3 GND IO` | D1 / GPIO1 |
| 1-Wire, 4 headers, 4k7 pull-up | `3V3 DAT GND` | D2 / GPIO2 |
| WS2812, 330 ohm in series | screw terminal, see below | D3 / GPIO21 |
| I2C, 4 headers, 4k7 pull-ups | `3V3 GND SCL SDA` | D5 / GPIO23, D4 / GPIO22 |
| SPI | `3V3 GND MOSI CS SCK MISO` | D10, D6, D8, D9 |
| DHT, 10k pull-up | `3V3 DAT GND` | D7 / GPIO17 |

D0, D1 and D2 are the pins that can wake the ESP32-C6 from deep sleep.
Every pin of both XIAO sockets is also on a breakout header next to it.

Coprocessor socket (any XIAO format board, 3.3 V logic): I2C on D4/D5,
IR receiver on D3, IR LED on D2 through an NPN transistor. The other pins
go to the breakout only.

Power: 7-12 V DC jack, 5 V regulator in TO-220 (IN, GND, OUT), and a
Schottky diode to the 5 V rail. Each XIAO gets 5 V through its own Schottky
diode, so a USB cable in a XIAO never feeds the rail or the other board.
The 3.3 V rail comes from the main XIAO.

## LED strip power

The WS2812 output is a 5-pin 5.08 mm screw terminal (J4) on the right edge.
From the top: `GND` and `+5V` in from a supply sized for the strip, then
`5V`, `DAT` and `GND` out to the strip. 100 pixels at full white draw about
6 A, which the regulator, the diodes and a pin header cannot carry, so the
strip current never passes through them:

- 5 V goes between two neighbouring terminals, 2.6 mm wide on both layers.
- Ground returns on a 3 mm track on the bottom layer, inside the ground pour.

The same 5 V input also powers the rest of the board, so the DC jack is not
needed when a strip supply is connected. Without one, the strip runs from
the jack and regulator, which is good for about 1 A (some 16 pixels at full
white).

## Differences from 01c

- The WS2812 header is a screw terminal with its own 5 V input.
- The DHT header has moved to the left edge.

- SPI header has a sixth pin (MISO). The first five are unchanged.
- Pull-ups for I2C, 1-Wire and DHT are on the board.
- The IR LED is driven by a transistor from 5 V instead of directly from a pin.
- Four M3 mounting holes.
- No 5 V logic: the level shifter is gone because every XIAO is 3.3 V.

## Check before ordering

- XIAO row spacing is drawn as 15.24 mm. Measure a board first.
- Q1 is drawn with pin order E-B-C (PN2222A). A BC337 or BC547 is C-B-E and
  must be turned around.
- A 7805 gets hot with 12 V in and LEDs on the rail. A pin compatible
  switching module is the better choice.
- Check in the 3D viewer that the wire entries of J4 face the board edge.
- Inject power again further along a long strip; the strip's own copper is
  the next weak point after the board.

## Regenerating

The schematic and board are generated from `gen/design.py`. Regenerating
overwrites manual edits, so either edit in KiCad or regenerate, not both.

    sh gen/build.sh

The three scripts are also used by `../room-sensor-01a`, which points them at
its own `design.py` through `LANOT_DESIGN_DIR`.

runs the three generators (`gen_sch.py`, `gen_pcb.py`, `route.py`) and then
ERC and DRC. Close the project in KiCad first.

`route.py` uses Freerouting when it is installed under
`%LOCALAPPDATA%/freerouting` (or `FREEROUTING_JAR` points at the jar) and Java
is on the PATH; that takes a few seconds and gives a different layout each
run. Without it, or with `--builtin`, it uses a small grid router written for
this board, which takes about a minute.
