"""Single source of truth for lanot board 02a: parts, nets and placement.

Used by gen_sch.py (schematic), gen_pcb.py (placed board) and route.py.
Schematic positions are in units of 2.54 mm; board positions are in mm
relative to the top left corner of the board.
"""
import uuid

NAME = "board-02a"
TITLE = "lanot board 02a"
REV = "2.0a"
BOARD_W = 80.0
BOARD_H = 80.0
ORIGIN = (100.33, 60.96)  # board corner on the sheet, a multiple of 0.3175

_NS = uuid.UUID("6f0c1a52-2d0e-4c0b-9a51-0b02a0000000")


def uid(*key):
    return str(uuid.uuid5(_NS, "/".join(str(k) for k in key)))


FP = {
    "sock3": "Connector_PinSocket_2.54mm:PinSocket_1x03_P2.54mm_Vertical",
    "sock4": "Connector_PinSocket_2.54mm:PinSocket_1x04_P2.54mm_Vertical",
    "sock6": "Connector_PinSocket_2.54mm:PinSocket_1x06_P2.54mm_Vertical",
    "hdr7": "Connector_PinHeader_2.54mm:PinHeader_1x07_P2.54mm_Vertical",
    "r": "Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal",
    "c": "Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P5.00mm",
    "cp": "Capacitor_THT:CP_Radial_D10.0mm_P5.00mm",
    "d": "Diode_THT:D_DO-41_SOD81_P10.16mm_Horizontal",
    "led3": "LED_THT:LED_D3.0mm",
    "led5": "LED_THT:LED_D5.0mm",
    "jack": "Connector_BarrelJack:BarrelJack_Horizontal",
    "to220": "Package_TO_SOT_THT:TO-220-3_Vertical",
    "to92": "Package_TO_SOT_THT:TO-92_Inline_Wide",
    "ir": "OptoDevice:Vishay_MINICAST-3Pin",
    "hole": "MountingHole:MountingHole_3.2mm_M3",
    "xiao": "lanot:XIAO_Socket",
    "term5": ("TerminalBlock_Phoenix:"
              "TerminalBlock_Phoenix_MKDS-1,5-5-5.08_1x05_P5.08mm_Horizontal"),
}

PARTS = []


def _compact(row):
    """Schematic rows were drawn on a taller sheet; close the gaps to fit A3."""
    return row - 16 if row >= 78 else row - 8 if row >= 46 else row


def part(ref, value, sym, fp, nets, sch, pcb=None, **kw):
    """nets: list in pin-number order (1..n). pcb: (x, y, rotation)."""
    sch = (sch[0], _compact(sch[1]))
    PARTS.append(dict(ref=ref, value=value, sym=sym, fp=FP[fp] if fp else "",
                      nets={str(i + 1): n for i, n in enumerate(nets)},
                      sch=sch, pcb=pcb, **kw))


def conn(ref, value, nets, sch, pcb, lab, labels=None, title=None, kind=None,
         lab_off=1.7):
    n = len(nets)
    fp = kind or {3: "sock3", 4: "sock4", 6: "sock6", 7: "hdr7"}[n]
    part(ref, value, "Connector_Generic:Conn_01x%02d" % n, fp, nets, sch, pcb,
         lab=lab, labels=labels or nets, title=title, hide_ref=True,
         lab_off=lab_off)


# --- Main controller: Seeed XIAO ESP32C6 in a socket -----------------------
MAIN = ["ADC", "IO", "OW", "LED_DAT", "SDA", "SCL", "SPI_CS",          # D0-D6
        "DHT", "SPI_SCK", "SPI_MISO", "SPI_MOSI", "+3V3", "GND", "VBUS_MAIN"]
XIAO_SILK = ["D0", "D1", "D2", "D3", "D4", "D5", "D6"]
XIAO_SILK_R = ["5V", "GND", "3V3", "D10", "D9", "D8", "D7"]

part("A1", "XIAO ESP32C6", "lanot:XIAO_ESP32C6", "xiao", MAIN, (42, 58),
     (27.94, 17.78, 0))
conn("J15", "A1 left", MAIN[0:7], (18, 58), (15.24, 10.16, 0), "R", XIAO_SILK)
conn("J16", "A1 right", MAIN[:6:-1], (70, 58), (40.64, 10.16, 0), "L", XIAO_SILK_R)

# --- Coprocessor: any XIAO format board (replaces Nano + level shifter) ----
CO = ["CO_D0", "CO_D1", "IR_TX", "IR_RX", "SDA", "SCL", "CO_D6",
      "CO_D7", "CO_D8", "CO_D9", "CO_D10", "CO_3V3", "GND", "VBUS_CO"]
part("A2", "XIAO (coprocessor)", "lanot:XIAO", "xiao", CO, (118, 58),
     (60.96, 17.78, 0))
conn("J17", "A2 left", CO[0:7], (94, 58), (48.26, 10.16, 0), "R", XIAO_SILK)
conn("J18", "A2 right", CO[:6:-1], (146, 58), (73.66, 10.16, 0), "L", XIAO_SILK_R)

# --- Power ------------------------------------------------------------------
part("J1", "7-12V DC", "Connector:Barrel_Jack_Switch", "jack",
     ["VIN", "GND", "GND"], (12, 18), (14.5, 66.04, 0))
part("C2", "330n", "Device:C", "c", ["VIN", "GND"], (26, 28), (19.05, 69.85, 0))
part("U1", "L7805", "Regulator_Linear:L7805", "to220", ["VIN", "GND", "VREG"],
     (36, 17), (20.32, 76.2, 0))
part("C3", "100n", "Device:C", "c", ["VREG", "GND"], (46, 28), (27.94, 69.85, 0))
part("D1", "1N5817", "Device:D_Schottky", "d", ["+5V", "VREG"], (58, 17),
     (31.75, 76.2, 0))
part("C1", "470u", "Device:C_Polarized", "cp", ["+5V", "GND"], (58, 28),
     (38.1, 67.31, 0))
part("D2", "1N5817", "Device:D_Schottky", "d", ["VBUS_MAIN", "+5V"], (82, 14),
     (43.18, 30.48, 0))
part("D3", "1N5817", "Device:D_Schottky", "d", ["VBUS_CO", "+5V"], (82, 22),
     (57.15, 30.48, 0))
part("R3", "1k", "Device:R", "r", ["+5V", "LED5_A"], (104, 18), (48.26, 71.12, 0))
part("D4", "5V", "Device:LED", "led3", ["GND", "LED5_A"], (114, 18),
     (49.53, 76.2, 0))
part("R4", "470", "Device:R", "r", ["+3V3", "LED3_A"], (132, 18), (58.42, 71.12, 0))
part("D5", "3V3", "Device:LED", "led3", ["GND", "LED3_A"], (142, 18),
     (59.69, 76.2, 0))
for i, net in enumerate(["VIN", "+5V", "+3V3", "GND"]):
    part("#FLG%02d" % (i + 1), "PWR_FLAG", "power:PWR_FLAG", None, [net],
         (10 + 5 * i, 34))

# --- Headers (same pin order as rev 1.0c) -----------------------------------
conn("J2", "ADC", ["ADC", "GND", "+3V3"], (18, 84), (7.62, 10.16, 0), "L",
     ["ADC", "GND", "3V3"])
conn("J3", "IO", ["+3V3", "GND", "IO"], (18, 92), (7.62, 20.32, 0), "L",
     ["3V3", "GND", "IO"])
# LED strip on a screw terminal, bottom to top: GND, DAT, 5V to the strip, then
# 5V and GND in from a supply sized for the strip. See FAT_TRACKS below.
LED_X, LED_Y = 73.9775, 55.88      # pin 1; pins run up, 5.08 mm apart
conn("J4", "WS2812 + 5V in", ["GND", "WS_DAT", "+5V", "+5V", "GND"], (18, 100),
     (LED_X, LED_Y, 90), "L", ["GND", "DAT", "5V", "+5V", "GND"], kind="term5",
     lab_off=6.3)
part("R1", "330", "Device:R", "r", ["LED_DAT", "WS_DAT"], (34, 100),
     (55.88, 45.72, 0))
conn("J5", "DHT", ["+3V3", "DHT", "GND"], (18, 112), (7.62, 31.75, 0), "L",
     ["3V3", "DAT", "GND"])
part("R6", "10k", "Device:R", "r", ["+3V3", "DHT"], (34, 112), (55.88, 35.56, 0))
conn("J6", "SPI", ["+3V3", "GND", "SPI_MOSI", "SPI_CS", "SPI_SCK", "SPI_MISO"],
     (56, 86), (48.26, 63.5, 90), "D", ["3V3", "GND", "MOSI", "CS", "SCK", "MISO"],
     title=None)
I2C = ["+3V3", "GND", "SCL", "SDA"]
for i, (sx, sy, px, py) in enumerate([(78, 84, 17.78, 34.29), (78, 94, 17.78, 44.45),
                                      (96, 84, 33.02, 34.29), (96, 94, 33.02, 44.45)]):
    conn("J%d" % (7 + i), "I2C %d" % (i + 1), I2C, (sx, sy), (px, py, 90), "U",
         ["3V3", "GND", "SCL", "SDA"], title=("I2C%d" % (i + 1), -2.2, 0))
part("R7", "4k7", "Device:R", "r", ["+3V3", "SDA"], (108, 90), (45.72, 34.29, 0))
part("R8", "4k7", "Device:R", "r", ["+3V3", "SCL"], (114, 90), (45.72, 39.37, 0))
OW = ["+3V3", "OW", "GND"]
for i in range(4):
    conn("J%d" % (11 + i), "1-Wire %d" % (i + 1), OW,
         (78 + 18 * (i % 2), 104 + 8 * (i // 2)), (17.78 + 10.16 * i, 55.88, 90),
         "U", ["3V3", "DAT", "GND"],
         title=("1-Wire", -2.2, 0) if i == 0 else None)
part("R5", "4k7", "Device:R", "r", ["+3V3", "OW"], (108, 106), (45.72, 48.26, 0))

# --- Infrared, on the coprocessor ---------------------------------------------
part("U2", "TSOP38238", "Interface_Optical:TSOP581xx", "ir",
     ["IR_RX", "GND", "+3V3"], (132, 86), (58.42, 55.88, 0), hide_ref=True)
part("R9", "1k", "Device:R", "r", ["IR_TX", "IR_B"], (132, 104), (55.88, 39.37, 0))
part("Q1", "PN2222A", "Transistor_BJT:Q_NPN_EBC", "to92",
     ["GND", "IR_B", "IR_K"], (144, 104), (64.14, 66.04, 0))
part("D6", "IR LED", "Device:LED", "led5", ["IR_K", "IR_A"], (152, 92),
     (72.39, 62.39, 0), hide_ref=True)
part("R2", "47", "Device:R", "r", ["+5V", "IR_A"], (158, 104), (55.88, 42.55, 0))

for i, (x, y) in enumerate([(3.5, 3.5), (76.5, 3.5), (3.5, 76.5), (76.5, 76.5)]):
    part("H%d" % (i + 1), "M3", "Mechanical:MountingHole", "hole", [],
         (140 + 4 * i, 14), (x, y, 0), hide_ref=True)

POWER_NETS = ["+5V", "+3V3", "VIN", "VREG", "VBUS_MAIN", "VBUS_CO", "GND"]


def pcb_net(name):
    """Local labels on the root sheet give net names with a leading slash."""
    return "/" + name

# Free text on the silkscreen: (text, x, y, angle, size)
SILK = [
    ("lanot " + REV, 6.45, 54.5, 0, 1.0),
    ("7-12V DC", 8.5, 60.0, 0, 1.0),
    ("WSH", 6.45, 52.5, 0, 1.5),
    ("ESP32C6", 27.94, 17.3, 0, 1.0),
    ("COPROC", 60.96, 17.3, 0, 1.0),
    ("IR RX", 60.96, 52.9, 0, 0.9),
    ("IR TX", 73.5, 67.0, 0, 0.9),
    ("SPI", 50.0, 60.7, 0, 1.0),
    ("DHT", 7.62, 29.2, 0, 1.0),
    ("5V IN", 71.6, 31.4, 0, 1.0),
    ("LED", 62.5, 50.8, 0, 1.0),
]

SCH_TEXT = [(t, x, _compact(y)) for t, x, y in [
    ("Power: DC jack, 5 V regulator (or pin compatible switching module), "
     "Schottky diodes so USB on a XIAO never backfeeds the rail", 8, 8),
    ("Main controller: Seeed XIAO ESP32C6 in a socket, with breakout", 8, 46),
    ("Coprocessor: any XIAO format board on I2C (replaces Nano + level shifter)",
     88, 46),
    ("Headers, same pin order as rev 1.0c", 8, 78),
    ("Infrared (coprocessor)", 124, 78),
]]


# The penguin from board 01c, as polygons on a 30 x 45 grid (7.9 x 11.85 mm).
LOGO_AT = (2.5, 39.0)
LOGO_SCALE = 7.9 / 30
LOGO = [
    [(0, 0),(0, 3),(19, 3),(19, 4),(20, 4),(20, 5),(21, 5),(21, 7),(22, 7),(22, 8),(25, 8),(25, 9),(27, 9),(27, 11),(18, 11),(18, 12),(16, 12),(16, 13),(14, 13),(14, 15),(13, 15),(13, 16),(23, 16),(23, 17),(24, 17),(24, 18),(25, 18),(25, 20),(26, 20),(26, 22),(27, 22),(27, 32),(30, 32),(30, 0)],
    [(0, 3),(0, 32),(3, 32),(3, 22),(4, 22),(4, 20),(5, 20),(5, 16),(6, 16),(6, 12),(7, 12),(7, 9),(8, 9),(8, 7),(9, 7),(9, 5),(10, 5),(10, 4),(11, 4),(11, 3)],
    [(12, 16),(12, 18),(11, 18),(11, 22),(10, 22),(10, 27),(11, 27),(11, 31),(12, 31),(12, 33),(13, 33),(13, 34),(14, 34),(14, 35),(16, 35),(16, 34),(17, 34),(17, 33),(18, 33),(18, 31),(19, 31),(19, 27),(20, 27),(20, 21),(19, 21),(19, 16)],
    [(5, 31),(5, 32),(6, 32),(6, 31)],
    [(24, 31),(24, 32),(25, 32),(25, 31)],
    [(0, 32),(0, 33),(6, 33),(6, 32)],
    [(0, 32),(0, 33),(6, 33),(6, 32)],
    [(24, 32),(24, 33),(30, 33),(30, 32)],
    [(24, 32),(24, 33),(30, 33),(30, 32)],
    [(0, 33),(0, 41),(7, 41),(7, 40),(8, 40),(8, 39),(9, 39),(9, 38),(8, 38),(8, 36),(7, 36),(7, 34),(6, 34),(6, 33)],
    [(24, 33),(24, 34),(23, 34),(23, 36),(22, 36),(22, 38),(21, 38),(21, 39),(22, 39),(22, 40),(23, 40),(23, 41),(30, 41),(30, 33)],
    [(0, 41),(0, 42),(30, 42),(30, 41)],
    [(0, 41),(0, 42),(30, 42),(30, 41)],
    [(0, 42),(0, 45),(30, 45),(30, 42)],
]


# High current path for the LED strip, added after routing. 100 WS2812 at
# full white draw about 6 A, so the supply goes in and out on the same
# terminal block: 5 V between two neighbouring pins on both layers, ground
# back along a 3 mm track on the bottom layer.
# (net, layers, points, width)
FAT_TRACKS = [
    ("+5V", "FB", [(LED_X, LED_Y - 15.24), (LED_X, LED_Y - 10.16)], 2.6),
    ("GND", "B", [(LED_X, LED_Y - 20.32), (LED_X - 4.1, LED_Y - 20.32),
                  (LED_X - 4.1, LED_Y), (LED_X, LED_Y)], 3.0),
]
# Kept free of other tracks while routing: (layers, x1, y1, x2, y2)
KEEPOUTS = [
    ("B", LED_X - 6.0, LED_Y - 22.2, LED_X - 1.6, LED_Y + 1.9),
    ("FB", LED_X - 1.6, LED_Y - 14.0, LED_X + 1.6, LED_Y - 11.4),
]
