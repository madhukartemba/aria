"""Aria on an S3-PRO and ready-made modules, as data: modules, parts, connections and placement.

generate.py turns this into the KiCad schematic and board, case/board.py hands the sizes to the case.
"MEASURE" marks what must be checked against the real modules. All sizes in mm; x to the right,
y towards the back, seen from the top. Somebody in front of the device has small x on the right.
"""

PITCH = 2.54

# USB, optical output, line-in and line-out at the back (y = BOARD_H), the plugs for display, touch board and
# white LED at the front edge with nothing above them: the owner wants to reach them easily.
BOARD_W, BOARD_H = 90.0, 88.0
CORNER_FRONT, CORNER_BACK = 4.0, 5.0


def column(x, y0, names, first, pitch=PITCH):
    """Pads one below the other: (number, name, x, y)."""
    return [(str(first + i), n, x, y0 + i * pitch) for i, n in enumerate(names)]


# "height": from the board to the highest part of the module, as it is mounted here. For the case.

# ---- Edgehax S3-PRO, antenna to the front, USB to the back. Pin 1 (front left) is the origin -----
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
    body=(-2.9, -7.2, 28.3, S3_USB_END), height=7.5,
    notes=[("ANTENNA", 12.7, -4.5), ("Edgehax", 12.7, 45.0), ("S3-PRO", 12.7, 43.0), ("USB", 12.7, 54.6)],
)

# ---- ESP32 30-pin devkit (Techtonics, CP2102, USB-C), antenna to the right, in sockets ------------
# Origin: EN, the pin at the antenna end of the row towards the front.
# Pin order from the shop's photos; measured there like the S3-PRO: rows 25.75 mm apart, so 25.4.
ESP_ROW = 25.4
ESP_LEFT = "EN VP VN D34 D35 D32 D33 D25 D26 D27 D14 D12 D13 GND VIN".split()
ESP_RIGHT = "D23 D22 TX0 RX0 D21 D19 D18 D5 TX2 RX2 D4 D2 D15 GND 3V3".split()
SOCKET_HEIGHT = 8.5 + 2.5                  # female header and the plastic strip of the devkit's pins


def row(y, names, first):
    return [(str(first + i), n, -i * PITCH, y) for i, n in enumerate(names)]


ESP = dict(
    pads=row(0, ESP_LEFT, 1) + row(ESP_ROW, ESP_RIGHT, 16),
    body=(-45.0, -1.3, 5.8, 26.7), height=17.0,
    notes=[("ESP32 30-pin (Bluetooth)", -17.8, 13.7), ("in sockets", -17.8, 11.7), ("USB", -42.5, 12.7)],
)

# ---- PCM1808 module (Techtonics, 34 x 27 mm), line-in to the right -------------------------------
# Measured from the shop's top view: rows 25.4 mm apart, input pins 9.53 mm beyond the first column.
# Origin: middle of the first column (BCK / FMT); the module is turned by 180 degrees.
ADC = dict(
    pads=[(str(1 + i), n, -i * PITCH, 12.7) for i, n in enumerate("BCK OUT LRC SCK GND 3V3".split())]
    + [(str(7 + i), n, -i * PITCH, -12.7) for i, n in enumerate("FMT MD1 MD0 GND 3V3 5V".split())]
    + [("13", "LIN", 9.53, 2.15), ("14", "GND", 9.53, -0.39), ("15", "RIN", 9.53, -2.93)],
    body=(-23.2, -13.5, 10.6, 13.4), height=16.0,      # MEASURE: its capacitors
    notes=[("PCM1808 ADC", -9.0, 0)],
)

# ---- GY-PCM5102 (Hubtronics), turned: its jack points to the right -----------------------------------
# From an open recreation of this module, which matches the shop's photo. Origin: bottom left corner,
# which is the top left one when its writing is upright.
DAC = dict(
    pads=[(str(1 + i), n, 2.09 + i * PITCH, -1.5) for i, n in enumerate("SCK BCK DIN LCK GND VIN".split())]
    + [(str(7 + i), n, 1.25, -(7.96 + i * PITCH)) for i, n in
       enumerate("FLT DEMP XSMT FMT A3V3 AGND ROUT AGND LOUT".split())],
    body=(0, -31.5, 17.0, 0), height=9.5,
    notes=[("PCM5102", 11.4, -9.0), ("DAC", 11.4, -11.0)],
)
DAC_JACK = 2.5                             # its own jack sticks out this far on the right; it stays inside, unused

# ---- PJ-324M, 3.5 mm stereo jack with an M6 thread and nut, 6 mm high -------------------------------
# From the drawings of three makers (XKB, SOFNG, Chuangyue), which differ by up to 0.3 mm: middle values,
# in slots with some room; the slot of pin 5 is longer, for sockets sold without a brand (as on hardware/s31).
# Origin: axis at the front face, opening upwards, seen from the top.
# 1 sleeve, 2 ring, 5 tip; 3 and 4 are connected to 2 and 5 until a plug goes in.
# (number, name, x, y, slot along x?, length of the slot)
JACK_PADS = [("1", "S", 0, 1.65, True, 1.8), ("2", "R", 5.2, 9.6, False, 1.8), ("3", "RSW", 2.55, 8.6, False, 1.8),
             ("4", "TSW", -4.05, 13.0, True, 1.8), ("5", "T", -4.55, 6.0, False, 2.3)]
JACK_BODY = (-5.5, 0, 6.0, 14.2)
JACK_BARREL = 3.55
JACK_AXIS = 3.0                            # above the board

# ---- GY-302 (BH1750 light sensor), flat on its own straight header, its pins to the left -------------
# 13.9 x 18.5 mm (shop), pin order and sensor side from AZ-Delivery's datasheet, positions measured in the shop's photo.
# Origin: VCC. MEASURE: the sensor's distance from the pins, the case has a hole above it.
LIGHT = dict(
    pads=column(0, 0, "VCC GND SCL SDA ADDR".split(), 1),
    body=(-17.0, -1.87, 1.5, 12.03), height=5.6,
    notes=[("GY-302", -10.6, 9.6), ("LIGHT", -10.6, 0.6)],
)
LIGHT_SENSOR = (-10.2, 5.08)               # its middle

MODULES = {"S3_PRO": S3, "ESP32_30PIN": ESP, "PCM1808_MODULE": ADC, "GY_PCM5102": DAC, "GY_302": LIGHT}

R = "Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal"
JST = "Connector_JST:JST_PH_S%dB-PH-K_1x%02d_P2.00mm_Horizontal"
JST_HEIGHT = 4.8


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


# The middle of the optical cable, between USB and line-in. The LED lies flat, its tip towards the back;
# the case holds the plug and sets the LED's place (case/README.md).
OPTICAL_X = 47.5
OPTICAL_LEGS = 14.1                        # from the LED's legs to the back edge

# at = (x, y, rotation) of the footprint's origin (pin 1).
# About 2 mm between the modules; neighbouring pin strips need 2.6 mm from pin to pin.
PARTS = {
    "U1": module("S3_PRO", "ESP32-S3 S3-PRO N16R8", {
        "3V3": "+3V3", "5V": "+5V", "GND": "GND",
        "IO4": "BCK", "IO5": "LRCK", "IO6": "DAC_DIN", "IO18": "MCLK", "IO39": "ADC_OUT", "IO48": "XSMT",
        "IO21": "BT_BCK", "IO38": "BT_WS", "IO47": "BT_RX_DATA", "IO13": "BT_TX_DATA",
        "IO9": "BT_UART_TX", "IO10": "BT_UART_RX", "IO11": "BT_EN",
        "IO12": "BT_IO0", "IO14": "BT_BOOT_TX", "IO3": "BT_BOOT_RX",       # programming the ESP32, see README
        "IO15": "SDA", "IO16": "SCL", "IO17": "OPTICAL",
        "IO41": "LIGHT_ON",                          # the S3-PRO's own white LED: lights while music plays
        "IO1": "TOUCH1", "IO2": "TOUCH2", "IO7": "TOUCH3", "IO8": "TOUCH4",
    }, (3.9, BOARD_H - S3_USB_END, 0)),       # USB ports level with the back edge
    "U2": module("ESP32_30PIN", "ESP32 30-pin devkit", {
        "VIN": "+5V", "GND": "GND", "EN": "BT_EN", "D26": "BT_BCK", "D25": "BT_WS", "D23": "BT_RX_DATA",
        "D22": "BT_TX_DATA", "RX2": "BT_UART_TX", "TX2": "BT_UART_RX",
        "RX0": "BT_BOOT_TX", "TX0": "BT_BOOT_RX",
    }, (82.0, 11.2, 0)),
    "U3": module("PCM1808_MODULE", "PCM1808 module", {
        "BCK": "BCK", "LRC": "LRCK", "SCK": "MCLK", "OUT": "ADC_OUT", "GND": "GND", "3V3": "+3V3", "5V": "+5V",
        "FMT": "GND", "MD1": "GND", "MD0": "GND", "LIN": "IN_L", "RIN": "IN_R",
    }, (57.4, 53.4, 0)),
    "U4": module("GY_PCM5102", "GY-PCM5102 module", {
        "SCK": "GND", "BCK": "BCK", "DIN": "DAC_DIN", "LCK": "LRCK", "GND": "GND", "VIN": "+5V",
        "XSMT": "XSMT", "AGND": "GND", "ROUT": "OUT_R", "LOUT": "OUT_L",
    }, (70.0, 71.4, 0)),
    # Its end with the pins lies below the overhanging USB end of the ESP32's board; the sensor is clear of it
    "U5": module("GY_302", "GY-302 (BH1750) light sensor", {
        "VCC": "+3V3", "GND": "GND", "SCL": "SCL", "SDA": "SDA", "ADDR": "GND",      # address 0x23
    }, (43.35, 2.4, 0)),

    "J6": conn("LINE OUT", "aria:PJ-324M", [("S", "GND"), ("R", "OUT_R"), ("RSW", None), ("TSW", None), ("T", "OUT_L")],
               (79.9, BOARD_H, 180)),
    # Without a plug the socket's own switches connect both inputs to ground: no hum, and no resistors for it.
    "J7": conn("LINE IN", "aria:PJ-324M", [("S", "GND"), ("R", "IN_R"), ("RSW", "GND"), ("TSW", "GND"), ("T", "IN_L")],
               (60.9, BOARD_H, 180), "Pins 3 and 4 are its switches: they ground both inputs until a plug goes in"),
    # 30-pin devkits have no pin for GPIO 0: a short wire from their BOOT button ends here
    "J5": conn("IO0", "Connector_PinHeader_2.54mm:PinHeader_1x01_P2.54mm_Vertical", [("IO0", "BT_IO0")],
               (47.0, 6.6, 0), "Wire to GPIO 0 of the ESP32 (its BOOT button), so that the S3 can program it"),
    # The only resistors, one for each LED. Everything else has what it needs on its module.
    "R1": res("100", "OPTICAL", "OPTICAL_A", (35.2, 70.6, 0), "About 12 mA through the red LED"),
    "R2": res("100", "LIGHT_ON", "LIGHT_A", (34.2, 36.2, 90), "A few mA through the white LED. Same value as R1, 220 is fine too"),
    "D1": dict(kind="LED", value="LED 3 mm red", fp="aria:LED_FLAT_3MM", nets={"1": "GND", "2": "OPTICAL_A"},
               at=(OPTICAL_X - 1.27, BOARD_H - OPTICAL_LEGS, 0),
               note="Optical output (TOSLINK). Clear, about 650 nm, legs bent by 90 degrees. The square pad is the short leg"),
}

JST_PINS_Y = 6.6


def jst(ref, value, pins, left):
    """JST PH at the front edge with its side at x = left, opening to the front. Pin 1 has the largest x."""
    n = len(pins)
    PARTS[ref] = conn(value, JST % (n, n), pins, (left + 1.95 + 2 * (n - 1), JST_PINS_Y, 180))


# From the right to the left as seen from the front: below the touch board, behind the hole for the LED, behind the display.
# The first three stand in front of the S3's antenna, but 16 mm away from it.
jst("J1", "TOUCH A", [("3V3", "+3V3"), ("GND", "GND"), ("T1", "TOUCH1"), ("T2", "TOUCH2")], 2.2)
jst("J2", "TOUCH B", [("T3", "TOUCH3"), ("T4", "TOUCH4")], 13.1)
jst("J4", "LED", [("+", "LIGHT_A"), ("-", "GND")], 20.0)
jst("J3", "OLED", [("3V3", "+3V3"), ("GND", "GND"), ("SDA", "SDA"), ("SCL", "SCL")], 68.0)

# For M3 screws, from below through the case's base. The front edge is held by the case, without screws:
# there they would stand in front of the antennas.
HOLES = [(36.2, 83.5), (70.15, 80.5)]
SCREW_HEAD = 6.0

# Track width in mm. 3.3 V only feeds the small parts, about 0.1 A; 0.35 fits between two pins.
POWER_NETS = {"GND": 0.8, "+5V": 0.8, "+3V3": 0.35}

# No copper under and in front of the antennas: (x1, y1, x2, y2)
KEEPOUT = [(0.5, 9.3, 33.0, 28.0), (5.5, 28.0, 27.7, 32.0), (83.5, 0.5, 89.5, 38.0)]

# Around the jacks the front only has ground, so that no other track passes the audio lines there
GROUND_ONLY_FRONT = [(54.0, 73.5, 89.5, 87.5)]

TEXTS = [("ARIA", 16.6, 48.0, 2.2), ("S3 + modules, rev A", 16.6, 44.8, 1.0)]
LOGO = (17.0, 15.5)


# ---- checks of the placement --------------------------------------------------------------------------

def box(ref):
    """Outline of a part on the board: x1, y1, x2, y2."""
    part = PARTS[ref]
    x, y, rot = part["at"]
    name = part["fp"].split(":")[1]
    if name in MODULES:
        b = MODULES[name]["body"]
    elif name == "PJ-324M":
        b = JACK_BODY
    elif name.startswith("JST"):
        b = (-1.95, -1.35, 2 * (len(part["names"]) - 1) + 1.95, 6.25)
    elif name.startswith("PinHeader_1x01"):
        b = (-0.9, -0.9, 0.9, 0.9)
    elif part["kind"] == "R":
        b = (-0.8, -1.25, 7.62 + 0.8, 1.25)
    elif part["kind"] == "LED":
        b = (-0.75, -0.75, 3.29, 6.3)
    if rot == 180:
        b = (-b[2], -b[3], -b[0], -b[1])
    elif rot == 90:
        b = (b[1], -b[2], b[3], -b[0])
    elif rot == 270:
        b = (-b[3], b[0], -b[1], b[2])
    return x + b[0], y + b[1], x + b[2], y + b[3]


def gap(p, q):
    """Distance between two outlines, below 0 if they overlap."""
    return max(p[0] - q[2], q[0] - p[2], p[1] - q[3], q[1] - p[3])


def check():
    modules = [r for r in PARTS if PARTS[r]["kind"] == "MODULE"]
    # The light sensor's module reaches below the ESP32's board, not to its sockets, and the sensor looks past it
    socket = PARTS["U2"]["at"][0] - 14 * PITCH - PITCH / 2
    assert box("U5")[2] <= socket - 0.3 and PARTS["U5"]["at"][0] + LIGHT_SENSOR[0] <= box("U2")[0] - 3.5
    # Pin strips must not touch
    pins = []
    for ref in modules:
        x0, y0, _ = PARTS[ref]["at"]
        pins += [(ref, x0 + x, y0 + y) for _, _, x, y in MODULES[PARTS[ref]["fp"].split(":")[1]]["pads"]]
    for i, (a, ax, ay) in enumerate(pins):
        for b, bx, by in pins[i + 1:]:
            assert a == b or max(abs(ax - bx), abs(ay - by)) >= 2.6, (a, b, ax, ay, bx, by)
    # Room between all parts
    for i, a in enumerate(PARTS):
        for b in list(PARTS)[i + 1:]:
            if (a, b) == ("U2", "U5"):
                continue
            need = 1.9 if a in modules and b in modules else 0.4
            assert gap(box(a), box(b)) >= need, (a, b, round(gap(box(a), box(b)), 2))
    # Everything on the board; jacks, USB and plugs may reach its edge
    for r in PARTS:
        x1, y1, x2, y2 = box(r)
        assert x1 >= 0.5 and y1 >= (0 if "JST" in PARTS[r]["fp"] else 0.5) and x2 <= BOARD_W - 0.5 and y2 <= BOARD_H + 0.01, (r, box(r))
    assert box("U4")[2] + DAC_JACK <= BOARD_W
    # Nothing of metal within 15 mm in front of the S3's antenna; the light sensor's module lies beside that, 10 mm away
    for r in PARTS:
        assert r == "U1" or box(r)[0] > 26 or box(r)[1] > box("U1")[1] or box(r)[3] <= box("U1")[1] - 15, (r, box(r))
    # No screw head under or against anything
    for hx, hy in HOLES:
        for r in PARTS:
            x1, y1, x2, y2 = box(r)
            d = (max(x1 - hx, 0, hx - x2) ** 2 + max(y1 - hy, 0, hy - y2) ** 2) ** 0.5
            assert d >= SCREW_HEAD / 2 + 0.4, (r, hx, hy, round(d, 2))


check()
