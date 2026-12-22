"""The carrier board as data: modules, parts, connections and placement.

generate.py turns this into the KiCad schematic and board. Everything that depends on the
exact modules is here; "MEASURE" marks what must be checked against the real ones.
All sizes in mm; x to the right, y down, seen from the top.
"""

PITCH = 2.54

# Back of the device (USB, line-in, line-out) at the bottom, JST connectors for the front panel at
# the top. For a flat, square box with round corners (like an Apple TV), with the board close to the
# back wall and about 10 mm left at the front for the display and the plugs.
BOARD_W, BOARD_H = 90.0, 86.0
CORNER_FRONT, CORNER_BACK = 4.0, 5.0


def column(x, y0, names, first, pitch=PITCH):
    """Pads one below the other: (number, name, x, y)."""
    return [(str(first + i), n, x, y0 + i * pitch) for i, n in enumerate(names)]


# ---- Edgehax S3-PRO, antenna up, USB down. Pin 1 (top left) is the origin -----------------------
# Pin order from Edgehax's pinout PDF. Sizes measured in a photo of the real board, with the pin pitch
# and the 18.0 mm wide module as scale: rows 25.8 to 26.3 mm apart, so 25.4 (the other usual distance
# is 22.86). The board is about 31 mm wide at both ends and narrower in the middle.
# MEASURE: how far the USB ports reach beyond the last pin (2.3 mm in the photo, 4.1 in the PDF).
S3_ROW = 25.4
S3_USB_END = 53.34 + 3.2
S3_LEFT = "3V3 3V3 RST IO4 IO5 IO6 IO7 IO15 IO16 IO17 IO18 IO8 IO3 IO46 IO9 IO10 IO11 IO12 IO13 IO14 5V GND".split()
S3_RIGHT = "GND TX RX IO1 IO2 IO42 IO41 IO40 IO39 IO38 IO37 IO36 IO35 IO0 IO45 IO48 IO47 IO21 IO20 IO19 GND GND".split()
S3 = dict(
    pads=column(0, 0, S3_LEFT, 1) + column(S3_ROW, 0, S3_RIGHT, 23),
    body=(-2.9, -7.2, 28.3, S3_USB_END),
    notes=[("ANTENNA", 12.7, -4.5), ("Edgehax", 12.7, 43.0), ("S3-PRO", 12.7, 45.0), ("USB", 12.7, 54.6)],
)

# ---- ESP32 30-pin devkit (Techtonics, CP2102, USB-C), antenna to the right ------------------------
# Origin: EN, the pin at the antenna end of the row towards the front.
# Pin order from the shop's photos; measured there like the S3-PRO: rows 25.75 mm apart, so 25.4.
ESP_ROW = 25.4
ESP_LEFT = "EN VP VN D34 D35 D32 D33 D25 D26 D27 D14 D12 D13 GND VIN".split()
ESP_RIGHT = "D23 D22 TX0 RX0 D21 D19 D18 D5 TX2 RX2 D4 D2 D15 GND 3V3".split()
def row(y, names, first):
    return [(str(first + i), n, -i * PITCH, y) for i, n in enumerate(names)]


ESP = dict(
    pads=row(0, ESP_LEFT, 1) + row(ESP_ROW, ESP_RIGHT, 16),
    body=(-45.0, -1.3, 5.8, 26.7),
    notes=[("ESP32 30-pin (Bluetooth)", -17.8, 9.4), ("USB", -42.5, 12.7)],
)

# ---- PCM1808 module (Techtonics, 34 x 27 mm), line-in to the right -------------------------------
# Measured from the shop's top view: rows 25.4 mm apart, input pins 9.53 mm beyond the first column.
# Origin: middle of the first column (BCK / FMT); the module is turned by 180 degrees.
ADC = dict(
    pads=[(str(1 + i), n, -i * PITCH, 12.7) for i, n in enumerate("BCK OUT LRC SCK GND 3V3".split())]
    + [(str(7 + i), n, -i * PITCH, -12.7) for i, n in enumerate("FMT MD1 MD0 GND 3V3 5V".split())]
    + [("13", "LIN", 9.53, 2.15), ("14", "GND", 9.53, -0.39), ("15", "RIN", 9.53, -2.93)],
    body=(-23.2, -13.5, 10.6, 13.4),
    notes=[("PCM1808 ADC", -9.0, 0)],
)

# ---- GY-PCM5102 (Hubtronics), turned: its jack points to the right -----------------------------------
# From an open recreation of this module, which matches the shop's photo. Origin: bottom left corner,
# which is the top left one when its writing is upright.
DAC = dict(
    pads=[(str(1 + i), n, 2.09 + i * PITCH, -1.5) for i, n in enumerate("SCK BCK DIN LCK GND VIN".split())]
    + [(str(7 + i), n, 1.25, -(7.96 + i * PITCH)) for i, n in
       enumerate("FLT DEMP XSMT FMT A3V3 AGND ROUT AGND LOUT".split())],
    body=(0, -31.5, 17.0, 0),
    notes=[("PCM5102", 11.4, -11.0), ("DAC", 11.4, -9.0)],
)

# ---- PJ-320A, 3.5 mm 4-pole jack, 5 mm high --------------------------------
# From XKB's drawing; origin: middle of the front face, opening upwards. Contacts as on the PJ-320D of the
# same series: 1 sleeve, 2 ring 2, 3 ring 1, 4 tip.
JACK_PADS = [("1", "S", -2.3, 11.4), ("2", "R2", 2.3, 3.2), ("3", "R1", 2.3, 6.2), ("4", "T", 2.3, 10.2)]
JACK_PEGS = [(0, 1.6), (0, 8.6)]           # 1.4 mm holes
JACK_BODY = (-3.1, 0, 3.1, 12.2)
JACK_BARREL = 2.0

MODULES = {"S3_PRO": S3, "ESP32_30PIN": ESP, "PCM1808_MODULE": ADC, "GY_PCM5102": DAC}

R = "Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal"
JST = "Connector_JST:JST_PH_S%dB-PH-K_1x%02d_P2.00mm_Horizontal"


def res(value, a, b, at, note=""):
    return dict(kind="R", value=value, fp=R, nets={"1": a, "2": b}, at=at, note=note)


def conn(value, fp, pins, at, note=""):
    """pins: list of (name, net)."""
    return dict(kind="CONN", value=value, fp=fp, names=[p[0] for p in pins],
                nets={str(i + 1): p[1] for i, p in enumerate(pins)}, at=at, note=note)


def module(fp, value, nets, at):
    """nets by pin name; pins not listed stay open."""
    pads = MODULES[fp]["pads"]
    for n in nets:
        assert any(p[1] == n for p in pads), (fp, n)
    return dict(kind="MODULE", value=value, fp="aria:" + fp, nets={p[0]: nets.get(p[1]) for p in pads}, at=at)


# at = (x, y, rotation) of the footprint's origin (pin 1).
# About 2 mm between the modules; neighbouring socket strips need 2.6 mm from pin to pin.
PARTS = {
    "U1": module("S3_PRO", "ESP32-S3 S3-PRO N16R8", {
        "3V3": "+3V3", "5V": "+5V", "GND": "GND",
        "IO4": "BCK", "IO5": "LRCK", "IO6": "DAC_DIN", "IO18": "MCLK", "IO39": "ADC_OUT", "IO48": "XSMT",
        "IO21": "BT_BCK", "IO38": "BT_WS", "IO47": "BT_RX_DATA", "IO13": "BT_TX_DATA",
        "IO9": "BT_UART_TX", "IO10": "BT_UART_RX", "IO11": "BT_EN",
        "IO15": "SDA", "IO16": "SCL", "IO17": "LED_DATA",
        "IO1": "TOUCH1", "IO2": "TOUCH2", "IO7": "TOUCH3", "IO8": "TOUCH4",
    }, (5.4, BOARD_H - S3_USB_END, 0)),       # USB ports level with the back edge
    "U2": module("ESP32_30PIN", "ESP32 30-pin devkit", {
        "VIN": "+5V", "GND": "GND", "EN": "BT_EN", "D26": "BT_BCK", "D25": "BT_WS", "D23": "BT_RX_DATA",
        "D22": "BT_TX_DATA", "RX2": "BT_UART_TX", "TX2": "BT_UART_RX",
    }, (82.7, 11.2, 0)),
    "U3": module("PCM1808_MODULE", "PCM1808 module", {
        "BCK": "BCK", "LRC": "LRCK", "SCK": "MCLK", "OUT": "ADC_OUT", "GND": "GND", "3V3": "+3V3", "5V": "+5V",
        "FMT": "GND", "MD1": "GND", "MD0": "GND", "LIN": "IN_L", "RIN": "IN_R",
    }, (58.9, 53.4, 0)),
    "U4": module("GY_PCM5102", "GY-PCM5102 module", {
        "SCK": "GND", "BCK": "BCK", "DIN": "DAC_DIN", "LCK": "LRCK", "GND": "GND", "VIN": "+5V",
        "XSMT": "XSMT", "AGND": "GND", "ROUT": "OUT_R", "LOUT": "OUT_L",
    }, (71.5, 71.4, 0)),                       # its own jack stays inside, unused

    "J6": conn("LINE OUT", "aria:PJ-320A", [("S", "GND"), ("R2", "GND"), ("R1", "OUT_R"), ("T", "OUT_L")], (77.5, BOARD_H, 180)),
    "J7": conn("LINE IN", "aria:PJ-320A", [("S", "GND"), ("R2", "GND"), ("R1", "IN_R"), ("T", "IN_L")], (61.5, BOARD_H, 180)),
    "R1": res("47k", "XSMT", "GND", (14.0, 66.5, 0), "Optional: no pop from the DAC at power-on"),
}

I2C = [("3V3", "+3V3"), ("GND", "GND"), ("SDA", "SDA"), ("SCL", "SCL")]


def jst_row():
    """JST PH along the front edge, left to right."""
    x = 31.4
    for ref, value, pins in (
            ("J5", "LED 5V", [("5V", "+5V"), ("GND", "GND"), ("DATA", "LED_DATA")]),
            ("J1", "TOUCH A", [("3V3", "+3V3"), ("GND", "GND"), ("T1", "TOUCH1"), ("T2", "TOUCH2")]),
            ("J2", "TOUCH B", [("T3", "TOUCH3"), ("T4", "TOUCH4")]),
            ("J3", "OLED", I2C), ("J4", "LIGHT", I2C)):
        n = len(pins)
        PARTS[ref] = conn(value, JST % (n, n), pins, (x + 1.95 + 2 * (n - 1), 6.6, 180))
        x += 2 * (n - 1) + 3.9 + 1.7


jst_row()

HOLES = [(5.0, 5.0), (18.1, 79.5), (46.0, 78.5), (85.4, 77.5), (60.7, 23.9)]

# Track width in mm. 3.3 V only feeds the small parts, about 0.1 A; 0.35 fits between two pins.
POWER_NETS = {"GND": 0.8, "+5V": 0.8, "+3V3": 0.35}

# No copper under and in front of the antennas: (x1, y1, x2, y2)
KEEPOUT = [(0.5, 0.5, 29.9, 28.0), (7.0, 28.0, 29.2, 32.0), (84.2, 0.5, 89.5, 34.0)]

# Around the jacks the front only has ground, so that no other track passes the audio lines there
GROUND_ONLY_FRONT = [(52.0, 73.0, 89.5, 85.5)]

TEXTS = [("ARIA", 18.1, 48.0, 2.2), ("carrier A", 18.1, 51.2, 1.0)]


def check():
    """Socket strips must not touch."""
    pins = []
    for ref in ("U1", "U2", "U3", "U4"):
        x0, y0, _ = PARTS[ref]["at"]
        name = PARTS[ref]["fp"].split(":")[1]
        seen = set()
        for num, _, x, y in MODULES[name]["pads"]:
            if num not in seen:
                seen.add(num); pins.append((ref, x0 + x, y0 + y))
    for i, (a, ax, ay) in enumerate(pins):
        for b, bx, by in pins[i + 1:]:
            assert a == b or max(abs(ax - bx), abs(ay - by)) >= 2.6, (a, b, ax, ay, bx, by)


check()


def gaps():
    """Room between the modules, by their outlines."""
    out = []
    refs = ("U1", "U2", "U3", "U4")
    box = {}
    for ref in refs:
        x, y, _ = PARTS[ref]["at"]
        a = MODULES[PARTS[ref]["fp"].split(":")[1]]["body"]
        box[ref] = (x + a[0], y + a[1], x + a[2], y + a[3])
    for i, a in enumerate(refs):
        for b in refs[i + 1:]:
            p, q = box[a], box[b]
            dx, dy = max(p[0] - q[2], q[0] - p[2]), max(p[1] - q[3], q[1] - p[3])
            out.append((a, b, round(max(dx, dy), 1)))
    return out


assert all(g >= 1.9 for _, _, g in gaps()), gaps()
