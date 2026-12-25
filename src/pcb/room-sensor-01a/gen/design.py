"""Single source of truth for the lanot room sensor 01a: parts, nets, placement.

DRAFT. Battery powered ESP32-C6 node for the esp32c6-room-sensor firmware.
The generator scripts live in ../../board-02a/gen and read this file through
LANOT_DESIGN_DIR (see build.sh). Schematic positions are in units of 2.54 mm;
board positions are in mm relative to the top left corner of the board.
"""
import uuid

NAME = "room-sensor-01a"
TITLE = "lanot room sensor 01a (draft)"
REV = "0.1a"
BOARD_W = 60.0
BOARD_H = 55.0
ORIGIN = (100.33, 60.96)  # board corner on the sheet, a multiple of 0.3175

_NS = uuid.UUID("6f0c1a52-2d0e-4c0b-9a51-0b5e01a00000")


def uid(*key):
    return str(uuid.uuid5(_NS, "/".join(str(k) for k in key)))


FP = {
    "sock2": "Connector_PinSocket_2.54mm:PinSocket_1x02_P2.54mm_Vertical",
    "sock3": "Connector_PinSocket_2.54mm:PinSocket_1x03_P2.54mm_Vertical",
    "sock4": "Connector_PinSocket_2.54mm:PinSocket_1x04_P2.54mm_Vertical",
    "sock6": "Connector_PinSocket_2.54mm:PinSocket_1x06_P2.54mm_Vertical",
    "hdr6": "Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical",
    "jst2": "Connector_JST:JST_PH_B2B-PH-K_1x02_P2.00mm_Vertical",
    "r": "Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal",
    "c": "Capacitor_THT:C_Disc_D3.0mm_W1.6mm_P2.50mm",
    "cp": "Capacitor_THT:CP_Radial_D6.3mm_P2.50mm",
    "led3": "LED_THT:LED_D3.0mm",
    "to92": "Package_TO_SOT_THT:TO-92_Inline_Wide",
    "sot23": "Package_TO_SOT_SMD:SOT-23",
    "btn": "Button_Switch_THT:SW_PUSH_6mm",
    "hole": "MountingHole:MountingHole_3.2mm_M3",
    "mini": "RF_Module:ESP32-C6-MINI-1",
}

PARTS = []


def part(ref, value, sym, fp, nets, sch, pcb=None, **kw):
    """nets: list in pin-number order (1..n), or {pin: net}. Pins that are
    left out or None are unconnected. pcb: (x, y, rotation)."""
    if not isinstance(nets, dict):
        nets = {str(i + 1): n for i, n in enumerate(nets)}
    PARTS.append(dict(ref=ref, value=value, sym=sym, fp=FP[fp] if fp else "",
                      nets={k: v for k, v in nets.items() if v},
                      sch=sch, pcb=pcb, **kw))


def conn(ref, value, nets, sch, pcb, lab, labels=None, kind=None, lab_off=1.7):
    n = len(nets)
    part(ref, value, "Connector_Generic:Conn_01x%02d" % n, kind or "sock%d" % n,
         nets, sch, pcb, lab=lab, labels=labels or nets, hide_ref=True,
         lab_off=lab_off)


# --- Controller: ESP32-C6-MINI-1 module ---------------------------------------
# GPIO 0-7 are the LP pins: only they can wake the chip from deep sleep, and
# GPIO 0-6 are also ADC1. The sensor pins match the firmware defaults.
MX, MY = 30.0, 11.5     # module centre; the antenna ends at the top board edge
GPIO = {
    "IO0": "DOOR",          # ROOM_SENSOR_DOOR_GPIO
    "IO1": "PIR",           # ROOM_SENSOR_PIR_GPIO
    "IO2": "SW",            # ROOM_SENSOR_SWITCH_GPIO
    "IO3": "VBAT_SENSE",    # ROOM_SENSOR_BATTERY_GPIO (ADC1 channel 3)
    "IO4": "AUX",           # spare wake-capable input
    "IO5": "LED",           # find-the-switch LED, an LP pin so it can be held
    "IO6": "SDA",           # also LP I2C SDA
    "IO7": "SCL",           # also LP I2C SCL
    "IO8": "IO8",           # strapping pin, pulled up
    "IO9": "BOOT",          # strapping pin, low at reset = download mode
    "IO18": "IO18", "IO19": "IO19", "IO20": "IO20", "IO21": "IO21",
    "RXD0": "RX", "TXD0": "TX", "EN": "EN", "3V3": "+3V3",
}
MINI_PINS = {5: "IO2", 6: "IO3", 8: "EN", 9: "IO4", 10: "IO5", 12: "IO0",
             13: "IO1", 15: "IO6", 16: "IO7", 22: "IO8", 23: "IO9", 24: "IO18",
             25: "IO19", 26: "IO20", 27: "IO21", 30: "RXD0", 31: "TXD0", 3: "3V3"}
u1 = {str(n): GPIO[name] for n, name in MINI_PINS.items()}
u1.update({str(n): "GND" for n in [1, 2, 11, 14] + list(range(36, 54))})
part("U1", "ESP32-C6-MINI-1", "RF_Module:ESP32-C6-MINI-1", "mini", u1, (40, 62),
     (MX, MY, 0))
part("C4", "100n", "Device:C", "c", ["+3V3", "GND"], (66, 50), (18.5, 12.5, 0))
part("R3", "10k", "Device:R", "r", ["+3V3", "EN"], (76, 50), (40.0, 17.0, 0))
part("C6", "1u", "Device:C", "c", ["EN", "GND"], (84, 56), (50.5, 17.0, 0))
part("SW1", "RESET", "Switch:SW_Push", "btn", ["EN", "GND"], (96, 54),
     (40.0, 8.5, 0), hide_ref=True)
part("R4", "10k", "Device:R", "r", ["+3V3", "IO8"], (76, 66), (40.0, 20.0, 0))
part("SW2", "BOOT", "Switch:SW_Push", "btn", ["BOOT", "GND"], (96, 66),
     (50.0, 8.5, 0), hide_ref=True)
# 3.3 V USB-UART adapter. Hold BOOT, tap RESET, then flash.
conn("J2", "PROG", ["GND", "+3V3", "TX", "RX", "EN", "BOOT"], (116, 60),
     (23.65, 21.5, 90), "D", ["GND", "3V3", "TX", "RX", "EN", "BOOT"], kind="hdr6")

# --- Power: one Li-ion cell, reverse polarity FET, low quiescent regulator ---
part("J1", "Li-ion 1S", "Connector_Generic:Conn_01x02", "jst2", ["BAT_IN", "GND"],
     (12, 16), (5.0, 10.0, 0), hide_ref=True)
part("Q1", "AO3401A", "Transistor_FET:Q_PMOS_GSD", "sot23",
     ["GND", "VBAT", "BAT_IN"], (28, 16), (12.0, 10.0, 0))
part("C1", "1u", "Device:C", "c", ["VBAT", "GND"], (38, 22), (16.0, 9.0, 0))
part("U2", "MCP1700-3302E", "Regulator_Linear:MCP1700x-330xxTO", "to92",
     ["GND", "VBAT", "+3V3"], (50, 16), (9.5, 16.5, 0))
part("C2", "1u", "Device:C", "c", ["+3V3", "GND"], (62, 22), (18.0, 16.5, 0))
part("C3", "100u", "Device:C_Polarized", "cp", ["+3V3", "GND"], (70, 22),
     (3.0, 18.5, 0))
# Battery voltage: 2 x 1M to an ADC pin, 2 uA.
part("R1", "1M", "Device:R", "r", ["VBAT", "VBAT_SENSE"], (96, 16), (3.0, 23.5, 0))
part("R2", "1M", "Device:R", "r", ["VBAT_SENSE", "GND"], (104, 16), (3.0, 26.5, 0))
part("C5", "100n", "Device:C", "c", ["VBAT_SENSE", "GND"], (112, 16),
     (13.0, 25.0, 0))
for i, net in enumerate(["VBAT", "GND"]):
    part("#FLG%02d" % (i + 1), "PWR_FLAG", "power:PWR_FLAG", None, [net],
         (10 + 5 * i, 34))

# --- Sensors. Switches go between the pin and 3V3; pull-downs are external ----
conn("J3", "Door", ["+3V3", "DOOR"], (12, 90), (9.5, 51.0, 90), "U", ["3V3", "DOOR"])
part("R5", "1M", "Device:R", "r", ["DOOR", "GND"], (26, 90), (10.0, 42.5, 0))
part("C7", "100n", "Device:C", "c", ["DOOR", "GND"], (34, 90), (10.5, 39.5, 0))
conn("J4", "PIR", ["+3V3", "PIR", "GND"], (48, 90), (17.0, 51.0, 90), "U",
     ["3V3", "OUT", "GND"])
part("R6", "1M", "Device:R", "r", ["PIR", "GND"], (62, 90), (20.0, 42.5, 0))
conn("J5", "Switch", ["+3V3", "SW", "LED_A", "GND"], (76, 90), (27.0, 51.0, 90),
     "U", ["3V3", "SW", "LED", "GND"])
part("R7", "1M", "Device:R", "r", ["SW", "GND"], (90, 90), (30.0, 42.5, 0))
part("C8", "100n", "Device:C", "c", ["SW", "GND"], (98, 90), (31.0, 39.5, 0))
part("R8", "330k", "Device:R", "r", ["LED", "LED_A"], (106, 90), (32.0, 35.0, 0))
part("D1", "FIND", "Device:LED", "led3", ["GND", "LED_A"], (116, 90),
     (33.0, 30.0, 0), hide_ref=True)
part("SW3", "SWITCH", "Switch:SW_Push", "btn", ["+3V3", "SW"], (130, 90),
     (21.5, 28.0, 0), hide_ref=True)
conn("J6", "Aux", ["+3V3", "AUX", "GND"], (12, 104), (39.5, 51.0, 90), "U",
     ["3V3", "AUX", "GND"])
part("R9", "1M", "Device:R", "r", ["AUX", "GND"], (26, 104), (40.0, 42.5, 0))

# --- I2C sensors (SHT40 / HDC1080, OPT3001), same pin order as board 02a -----
I2C = ["+3V3", "GND", "SCL", "SDA"]
conn("J7", "I2C 1", I2C, (48, 104), (56.5, 20.0, 0), "L", ["3V3", "GND", "SCL", "SDA"])
conn("J8", "I2C 2", I2C, (66, 104), (56.5, 32.5, 0), "L", ["3V3", "GND", "SCL", "SDA"])
part("R10", "4k7", "Device:R", "r", ["+3V3", "SDA"], (82, 104), (42.0, 24.0, 0))
part("R11", "4k7", "Device:R", "r", ["+3V3", "SCL"], (90, 104), (42.0, 27.0, 0))

# --- Spare GPIO (not wake capable) -------------------------------------------
conn("J9", "Ext", ["+3V3", "GND", "IO18", "IO19", "IO20", "IO21"], (106, 106),
     (3.5, 31.5, 0), "R", ["3V3", "GND", "IO18", "IO19", "IO20", "IO21"])

for i, (x, y) in enumerate([(3.5, 3.5), (56.5, 3.5), (3.5, 51.5), (56.5, 51.5)]):
    part("H%d" % (i + 1), "M3", "Mechanical:MountingHole", "hole", [],
         (140 + 4 * i, 14), (x, y, 0), hide_ref=True)

POWER_NETS = ["+3V3", "VBAT", "BAT_IN", "GND"]


def pcb_net(name):
    """Local labels on the root sheet give net names with a leading slash."""
    return "/" + name


# Free text on the silkscreen: (text, x, y, angle, size)
SILK = [
    ("lanot", 49.9, 48.3, 0, 1.0),
    ("room " + REV, 49.9, 50.3, 0, 0.9),
    ("BAT", 6.0, 7.0, 0, 1.0),
    ("+", 1.6, 10.0, 0, 1.2),
    ("RESET", 43.25, 6.7, 0, 0.8),
    ("BOOT", 51.5, 6.7, 0, 0.8),
    ("PROG 3V3", 16.5, 21.5, 0, 0.8),
    ("SWITCH", 24.75, 35.2, 0, 0.8),
    ("FIND", 38.7, 30.0, 0, 0.8),
    ("I2C", 50.5, 31.0, 0, 1.0),
    ("EXT", 9.0, 30.0, 0, 0.8),
]

SCH_TEXT = [
    ("Power: one Li-ion cell, reverse polarity FET, low quiescent regulator, "
     "battery divider", 8, 8),
    ("Controller: ESP32-C6-MINI-1, reset/boot and 3.3 V UART programming header",
     8, 44),
    ("Sensors: door, PIR, switch with find-the-switch LED, aux, I2C, spare GPIO",
     8, 82),
]

LOGO_AT = (0, 0)
LOGO_SCALE = 1
LOGO = []
FAT_TRACKS = []
KEEPOUTS = []
