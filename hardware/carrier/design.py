"""The carrier board as data: modules, parts, connections and placement.

generate.py turns this into the KiCad schematic and board. Everything that depends on the
exact modules is here; "MEASURE" marks what must be checked against the real ones.
All sizes in mm; x to the right, y down, seen from the top.
"""

PITCH = 2.54

# Back of the device (USB, line-in, line-out) at the bottom, JST connectors for the front panel at
# the top; those for the touch module in the lid are at the back, in the middle. For a flat, square box with round corners (like an Apple TV), with the board close to the
# back wall and about 10 mm left at the front for the display and the plugs.
BOARD_W, BOARD_H = 90.0, 88.0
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

# ---- PJ-324M, 3.5 mm stereo jack with an M6 thread and nut, 6 mm high -------------------------------
# From the drawings of three makers (XKB, SOFNG, Chuangyue), which differ by up to 0.3 mm: middle values,
# in slots with some room. Origin: axis at the front face, opening upwards, seen from the top.
# 1 sleeve, 2 ring, 5 tip; 3 and 4 are connected to 2 and 5 until a plug goes in.
# (number, name, x, y, slot along x?)
JACK_PADS = [("1", "S", 0, 1.65, True), ("2", "R", 5.2, 9.6, False), ("3", "RSW", 2.55, 8.6, False),
             ("4", "TSW", -4.05, 13.0, True), ("5", "T", -4.55, 5.75, False)]
JACK_BODY = (-5.5, 0, 6.0, 14.2)
JACK_BARREL = 3.55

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
        "IO3": "LINE_DETECT",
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

    "J6": conn("LINE OUT", "aria:PJ-324M", [("S", "GND"), ("R", "OUT_R"), ("RSW", None), ("TSW", None), ("T", "OUT_L")],
               (81.4, BOARD_H, 180)),
    "J7": conn("LINE IN", "aria:PJ-324M", [("S", "GND"), ("R", "IN_R"), ("RSW", None), ("TSW", "LINE_SWITCH"), ("T", "IN_L")],
               (62.4, BOARD_H, 180)),
    # Resistors stand in the open, so that they can be soldered before or after the modules.
    "R1": res("47k", "XSMT", "GND", (42.5, 86.0, 0), "Optional: no pop from the DAC at power-on"),
    # Without a plug the jack connects LINE_SWITCH to the left input, which R2 holds near ground against
    # the S3's pull-up (45k): low. A plug opens the switch: high. R4 protects the S3's pin.
    "R2": res("10k", "GND", "IN_L", (56.4, 68.6, 0), "Plug detection of line-in"),
    "R3": res("10k", "GND", "IN_R", (56.4, 71.9, 0), "Same load on both channels as R2"),
    "R4": res("1k", "LINE_DETECT", "LINE_SWITCH", (42.5, 82.6, 0), "Plug detection of line-in"),
}

I2C = [("3V3", "+3V3"), ("GND", "GND"), ("SDA", "SDA"), ("SCL", "SCL")]


def jst(ref, value, pins, left, y, front):
    """JST PH with its left side at `left` and its pins at y, opening to the front or to the back."""
    n = len(pins)
    x = left + 1.95 + (2 * (n - 1) if front else 0)
    PARTS[ref] = conn(value, JST % (n, n), pins, (x, y, 180 if front else 0))


# Each one near its part. Front panel: LED at one end, display at the other, both away from the antennas.
jst("J5", "LED 5V", [("5V", "+5V"), ("GND", "GND"), ("DATA", "LED_DATA")], 31.4, 6.6, True)
jst("J4", "LIGHT", I2C, 45.0, 6.6, True)
jst("J3", "OLED", I2C, 60.6, 6.6, True)
# Touch module in the lid
jst("J1", "TOUCH A", [("3V3", "+3V3"), ("GND", "GND"), ("T1", "TOUCH1"), ("T2", "TOUCH2")], 36.6, 71.0, False)
jst("J2", "TOUCH B", [("T3", "TOUCH3"), ("T4", "TOUCH4")], 48.6, 71.0, False)

# For M3 screws, reachable with everything in place: see check_holes()
HOLES = [(5.0, 5.0), (85.0, 5.0), (38.0, 84.0), (71.65, 80.5)]
SCREW_HEAD = 6.0

# Track width in mm. 3.3 V only feeds the small parts, about 0.1 A; 0.35 fits between two pins.
POWER_NETS = {"GND": 0.8, "+5V": 0.8, "+3V3": 0.35}

# No copper under and in front of the antennas: (x1, y1, x2, y2)
KEEPOUT = [(0.5, 0.5, 29.9, 28.0), (7.0, 28.0, 29.2, 32.0), (84.2, 0.5, 89.5, 34.0)]

# Around the jacks the front only has ground, so that no other track passes the audio lines there
GROUND_ONLY_FRONT = [(55.5, 73.5, 89.5, 87.5)]

VERSION = "v1"
DATE = "Dec 2026"

# Logos (aria.pretty): name, x, y, on the underside? Ink only: no copper near the antenna.
LOGOS = [("MadhukarTemba_Logo", 16.5, 13.6, False), ("MadhukarTemba_Logo_Small", 16.5, 10.0, True)]

# Text, x, y, size, on the underside?
TEXTS = [
    (f"ARIA {VERSION}", 16.5, 20.6, 1.7, False),
    (f"ARIA CARRIER {VERSION}", 16.5, 14.4, 1.4, True),
    (f"{DATE}   {BOARD_W:.0f} x {BOARD_H:.0f} mm", 16.5, 17.0, 1.0, True),
    ("Power: 5 V, 2 A, USB-C", 16.5, 19.0, 1.0, True),
    ("github.com/madhukartemba/aria", 16.5, 21.0, 0.9, True),
]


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


def check_holes():
    """No screw head or resistor under or against a module, jack or connector."""
    boxes = {}
    for ref, part in PARTS.items():
        x, y, rot = part["at"]
        name = part["fp"].split(":")[1]
        if name in MODULES:
            b = MODULES[name]["body"]
        elif name == "PJ-324M":
            b = (-JACK_BODY[2], -JACK_BODY[3], -JACK_BODY[0], 0)          # turned by 180 degrees
        elif name.startswith("JST"):
            n = len(part["names"])
            b = (-1.95, -1.35, 2 * (n - 1) + 1.95, 6.25)
            if rot == 180:
                b = (-b[2], -b[3], -b[0], -b[1])
        elif part["kind"] == "R":
            b = (-0.8, -1.25, 7.62 + 0.8, 1.25)
        else:
            continue
        boxes[ref] = (x + b[0], y + b[1], x + b[2], y + b[3])
    for r in (k for k in boxes if PARTS[k]["kind"] == "R"):
        for other, q in boxes.items():
            p = boxes[r]
            assert other == r or max(p[0] - q[2], q[0] - p[2], p[1] - q[3], q[1] - p[3]) >= 0.4, (r, other)
    out = []
    for hx, hy in HOLES:
        for ref, (x1, y1, x2, y2) in boxes.items():
            d = (max(x1 - hx, 0, hx - x2) ** 2 + max(y1 - hy, 0, hy - y2) ** 2) ** 0.5
            assert d >= SCREW_HEAD / 2 + 0.4, (ref, hx, hy, round(d, 2))
            out.append((round(d - SCREW_HEAD / 2, 1), ref, (hx, hy)))
    return min(out)


check_holes()
