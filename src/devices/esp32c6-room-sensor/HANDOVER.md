# Handover: battery room sensors and the new boards

Written 2026-11-17 for whoever continues this work, human or model. It
records what a long working session decided and learned that the code and
the READMEs do not show.

## Goal

Replace the MicroPython `esp32-room-*` devices with battery powered ESP32-C6
nodes, about one per room, that sleep at tens of microamps and report door,
motion, light switch and later temperature, humidity and light over ESP-NOW
to the existing `esp32-espnow-bridge`. The owner wants it cheap and wants to
learn from it. The message format `<room>_<source>_<state>` must not change.

## Where things are

| Path | What | State |
|---|---|---|
| `src/devices/esp32c6-room-sensor/` | ESP-IDF firmware | Builds on ESP-IDF v6.1.1, PC test passes, never run on hardware |
| `src/devices/esp32c6-room-sensor/handleliste.md` | Shopping list (Norwegian) | Prices read 2026-11-14 |
| `src/pcb/board-02a/` | Mains powered main board, two XIAO sockets, successor to Fritzing board 01c | ERC/DRC clean, not reviewed, not ordered |
| `src/pcb/room-sensor-01a/` | Battery sensor board, bare ESP32-C6-MINI-1 | First draft, ERC/DRC clean, not to be ordered yet |
| `src/pcb/board-02a/gen/` | Generator scripts for both boards | |

Each directory has a README with the details. Read those first.

## Order of work the owner has in mind

1. Buy XIAO ESP32C6 boards and the parts in `handleliste.md`.
2. Run the firmware on a XIAO on a breadboard and measure sleep current and
   the cost of a wake-up (a Nordic PPK2 is recommended in the list).
3. Adjust `room-sensor-01a` to what the measurements show, then order it.
4. Board 02a is separate and can be ordered once its own checks are done
   (see its README, "Check before ordering").

The boards are to be ordered from a fabricator, not made at home.

## Firmware: what is missing

- Never run on hardware. The wake-up cost in the power budget is an estimate.
- I2C sensors are not read yet. Planned: detect HDC1080 or SHT40, and
  OPT3001, and send the values with the heartbeat.
- The find-the-switch LED output is not implemented. The idea is an LED at
  10-20 uA through 330k, lit while the chip sleeps, on an LP pin (GPIO 0-7).
  Holding a pin that is not an LP pin during deep sleep has been reported to
  cost hundreds of uA.
- `ROOM_SENSOR_XIAO_ANTENNA` drives GPIO3 and GPIO14. It must be off on the
  room sensor board, where GPIO3 measures the battery.

## Boards: how they are made

Both boards are generated from a `gen/design.py` (parts, nets, placement) by
three scripts in `src/pcb/board-02a/gen/`: `gen_sch.py` writes the schematic
with a short wire and a net label on every pin, `gen_pcb.py` places the
footprints, and `route.py` routes with Freerouting and adds a ground pour on
the bottom. `sh gen/build.sh` in a board directory runs all of it and then
ERC and DRC. The KiCad files are output; change `design.py`.

Tools on this machine: KiCad 10.0.8 in `H:\KiCad\10.0` (use its
`bin\python.exe` for `pcbnew`), Freerouting 2.5.0 in
`%LOCALAPPDATA%\freerouting`, Java 25, ESP-IDF v6.1.1 in `H:\Espressif`.

Things that cost time:

- Close the project in KiCad before regenerating, or KiCad keeps old files.
- Regenerating reroutes the board. Freerouting does not give the same
  tracks twice, so do not regenerate board 02a without a reason: the owner
  has looked at the current routing.
- `route.py` needs the unrouted board from `gen_pcb.py`; it refuses a board
  that already has tracks.
- Net names in the board need a leading `/` (`design.pcb_net`), or the
  schematic parity check fails. Unused pins need KiCad's
  `unconnected-(REF-NAME-PadN)` names; `gen_pcb.py` adds them.
- Freerouting narrows tracks to 75 % in tight spots, so the minimum track
  width in the project is 0.15 mm.
- Patching Python through a shell heredoc turns `\n` and `\10` inside the
  patch into real characters. Use the editor tool for such changes.
- A change to the shared scripts must leave board 02a's output unchanged.
  Check by copying its `design.py` to a scratch `gen/` directory, running
  `gen_sch.py` with `LANOT_DESIGN_DIR` set to it, and comparing the schematic.
- KiCad 10 ships ESP32-C6-MINI-1 only; there is no WROOM-1 symbol or
  footprint in its library.

## Open decisions

For the room sensor board, see "Open questions" in its README: regulator
peak current, module type, charging, USB, strapping pins, capacitor leakage.
Several facts there were written from memory and are marked as unchecked.

For board 02a: the XIAO socket row spacing (15.24 mm) was drawn from memory
and must be measured against a real XIAO; Q1 assumes E-B-C pin order; the
7805 runs hot and a pin compatible switching module is better. Gerber and
drill files have not been generated for either board.

Offered to the owner and not yet answered: production files for board 02a
(JLCPCB or Aisler format), and an MCP23017 port expander on board 02a.
