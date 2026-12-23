"""Aria v2 as data: parts, connections and placement. generate.py draws it.

One board with bare chips: ESP32-S3-WROOM-1, ESP32-WROOM-32E, DAC, ADC, power, touch, light.
All sizes in mm; x to the right, y towards the back, seen from the top. Pins are named as in
KiCad's symbol libraries, from which generate.py takes the pin numbers.
"""

VERSION, DATE = "v2", "Dec 2026"
W, H = 71.0, 77.0
CORNER = 5.0

FP_R = "Resistor_SMD:R_0603_1608Metric"
FP_C = "Capacitor_SMD:C_0603_1608Metric"
FP_C8 = "Capacitor_SMD:C_0805_2012Metric"
PARTS = {}


def ic(ref, value, symbol, fp, nets, at, lcsc="", note=""):
    """symbol: library:name in KiCad's libraries, or a list of pin names for pins 1, 2, 3..."""
    PARTS[ref] = dict(kind="IC", value=value, symbol=symbol, fp=fp, by_name=nets, at=at, lcsc=lcsc, note=note)


def two(kind, ref, value, fp, a, b, near, lcsc="", note=""):
    """A two-pin part. near: (part, pin number) it serves, or a fixed (x, y, rotation)."""
    PARTS[ref] = dict(kind=kind, value=value, fp=fp, nets={"1": a, "2": b}, near=near, lcsc=lcsc, note=note)


_n = dict(R=0, C=0)


def R(value, a, b, near, note=""):
    _n["R"] += 1
    two("R", f"R{_n['R']}", value, FP_R, a, b, near, LCSC[value], note)


def C(value, a, near, b="GND", note=""):
    _n["C"] += 1
    big = value in ("10u", "22u")
    two("C", f"C{_n['C']}", value, FP_C8 if big else FP_C, a, b, near, LCSC[value], note)


LCSC = {"22": "C23345", "33": "C23140", "330": "C23138", "470": "C23179", "1k": "C21190", "4k7": "C23162", "5k1": "C23186",
        "10k": "C25804", "12k": "C22790", "22k": "C31850", "47k": "C25819", "100k": "C25803",
        "100p": "C14858", "2n2": "C1604", "100n": "C14663", "1u": "C15849", "2u2": "C23630", "10u": "C15850", "22u": "C45783"}

# ---- USB-C: power, USB audio, flashing -------------------------------------------------------------
ic("J1", "USB-C", "Connector:USB_C_Receptacle_USB2.0_16P", "Connector_USB:USB_C_Receptacle_GCT_USB4110", {
    "VBUS": "VBUS", "GND": "GND", "SHIELD": "GND", "CC1": "CC1", "CC2": "CC2", "D+": "USB_P", "D-": "USB_N"},
   (14.3, H - 3.68, 0), "C5143397", "Same connector as on ir_hub V3 and esp_click")
R("5k1", "CC1", "GND", ("J1", "A5"))
R("5k1", "CC2", "GND", ("J1", "B5"))
ic("U6", "SRV05-4", "Power_Protection:SRV05-4", "Package_TO_SOT_SMD:SOT-23-6", {
    "IO1": "USB_N", "IO4": "USB_N", "IO2": "USB_P", "IO3": "USB_P", "VN": "GND", "VP": "VBUS"}, (14.3, H - 11.4, 90), "C85364",
   "USBLC6-2SC6 fits as well; this one has no extra fee at JLCPCB")
R("22", "USB_N", "USB_DM", ("U1", "13"))
R("22", "USB_P", "USB_DP", ("U1", "14"))
two("F", "F1", "2 A polyfuse", "Fuse:Fuse_1812_4532Metric", "VBUS", "+5V", (22.6, H - 11.6, 0), "C21010")

# ---- 3.3 V for everything digital ----------------------------------------------------------------------
ic("U5", "TLV62569DBV", "Regulator_Switching:TLV62569DBV", "Package_TO_SOT_SMD:SOT-23-5", {
    "VIN": "+5V", "EN": "+5V", "GND": "GND", "SW": "SW", "FB": "FB"}, (5.0, 50.5, 180), "C141836")
two("L", "L1", "2.2 uH", "Inductor_SMD:L_Sunlord_SWPA4030S", "SW", "+3V3", (10.8, 50.1, 0), "C36409")
C("10u", "+5V", ("U5", "4"))
C("100n", "+5V", ("U5", "4"))
C("22u", "+3V3", ("L1", "2"))
R("100k", "+3V3", "FB", ("U5", "5"))
R("22k", "FB", "GND", ("U5", "5"), "3.33 V")

# ---- quiet supply for the audio chips -------------------------------------------------------------------
BEAD = ("Inductor_SMD:L_0603_1608Metric", "C14709")
two("FB", "FB1", "120 ohm bead", BEAD[0], "+5V", "+5VA", ("U7", "1"), BEAD[1])
ic("U7", "TPS7A2033", "Regulator_Linear:LP5907MFX-3.3", "Package_TO_SOT_SMD:SOT-23-5", {
    "IN": "+5VA", "EN": "+5VA", "GND": "GND", "OUT": "+3V3A"}, (61.7, 43.5, 0), "C2862740", "LP5907MFX-3.3 fits as well")
C("1u", "+5VA", ("U7", "1"))
C("1u", "+3V3A", ("U7", "5"), note="No more than 10 uF in total on +3V3A")

# ---- ESP32-S3: Wi-Fi, USB, audio ---------------------------------------------------------------------------
ic("U1", "ESP32-S3-WROOM-1-N16R8", "RF_Module:ESP32-S3-WROOM-1", "RF_Module:ESP32-S3-WROOM-1", {
    "3V3": "+3V3", "GND": "GND", "EN": "S3_EN", "IO0": "S3_BOOT", "USB_D-": "USB_DM", "USB_D+": "USB_DP",
    "TXD0": "S3_TX", "RXD0": "S3_RX",
    "IO4": "BCK_S3", "IO5": "LRCK_S3", "IO6": "DIN_S3", "IO18": "MCLK_S3", "IO39": "ADC_OUT", "IO48": "XSMT", "IO3": "LINE_DETECT",
    "IO21": "BT_BCK", "IO38": "BT_WS", "IO47": "BT_RX_DATA", "IO13": "BT_TX_DATA",
    "IO9": "BT_UART_TX", "IO10": "BT_UART_RX", "IO11": "BT_EN", "IO12": "BT_BOOT",
    "IO15": "SDA", "IO16": "SCL", "IO14": "S3_IO14", "IO42": "STATUS_S3", "IO17": "LED_S3",
    "IO1": "TOUCH1_S3", "IO2": "TOUCH2_S3", "IO7": "TOUCH3_S3", "IO8": "TOUCH4_S3"}, (13.2, 26.35, 90), "C2913202", "Antenna in the left cut-out")
C("22u", "+3V3", ("U1", "2"))
C("100n", "+3V3", ("U1", "2"))
R("10k", "+3V3", "S3_EN", ("U1", "3"))
C("1u", "S3_EN", ("U1", "3"))
R("10k", "+3V3", "S3_BOOT", ("U1", "27"))
SW = "aria:BUTTON_SIDE"                                         # as on esp_click; pressed through the back wall
two("SW", "SW1", "RESET", SW, "S3_EN", "GND", (30.1, H - 1.6, 180), "C2910651", "YTS-A002-2")
two("SW", "SW2", "BOOT", SW, "S3_BOOT", "GND", (36.6, H - 1.6, 180), "C2910651", "YTS-A002-2")
R("33", "BCK_S3", "BCK", ("U1", "4"))
R("33", "LRCK_S3", "LRCK", ("U1", "5"))
R("33", "DIN_S3", "DAC_DIN", ("U1", "6"))
R("33", "MCLK_S3", "MCLK", ("U1", "11"))

# ---- ESP32: Bluetooth. The S3 programs it through UART0, EN and BOOT ------------------------------------------
two("FB", "FB2", "120 ohm bead", BEAD[0], "+3V3", "+3V3_BT", ("U2", "2"), BEAD[1])
ic("U2", "ESP32-WROOM-32E-N4", "RF_Module:ESP32-WROOM-32E", "RF_Module:ESP32-WROOM-32E", {
    "VDD": "+3V3_BT", "GND": "GND", "EN": "BT_EN", "IO0": "BT_BOOT", "RXD0/IO3": "BT_UART_TX", "TXD0/IO1": "BT_UART_RX",
    "IO26": "BT_BCK", "IO25": "BT_WS", "IO23": "BT_RX_DATA", "IO22": "BT_TX_DATA",
    "IO32": "BT_SDA", "IO33": "BT_SCL", "IO27": "BT_IO27", "IO4": "STATUS_BT"}, (57.75, 26.35, 270), "C701341",
   "Antenna in the right cut-out")
C("22u", "+3V3_BT", ("U2", "2"))
C("100n", "+3V3_BT", ("U2", "2"))
R("10k", "+3V3_BT", "BT_EN", ("U2", "3"))
C("1u", "BT_EN", ("U2", "3"))
R("10k", "+3V3_BT", "BT_BOOT", ("U2", "25"))

# ---- DAC, line-out --------------------------------------------------------------------------------------------
ic("U4", "PCM5102A", "Audio:PCM5102A", "Package_SO:TSSOP-20_4.4x6.5mm_P0.65mm", {
    "CPVDD": "+3V3A", "AVDD": "+3V3A", "DVDD": "+3V3A", "CPGND": "GND", "AGND": "GND", "DGND": "GND",
    "DEMP": "GND", "FLT": "GND", "SCK": "GND", "FMT": "GND", "CAPP": "CAPP", "CAPM": "CAPM", "VNEG": "VNEG", "LDOO": "LDOO",
    "OUTL": "DAC_L", "OUTR": "DAC_R", "BCK": "BCK", "DIN": "DAC_DIN", "LRCK": "LRCK", "XSMT": "XSMT"},
   (60.05, 51.9, 90), "C107671", "PCM5102, PCM5101A and PCM5100A fit as well")
# Placed by hand in the order of the pins, live pad towards the chip: the charge pump (CAPP, CAPM, VNEG)
# must not run along the outputs, which leave between C13 and C15.
C("2u2", "CAPP", (58.15, 57.35, 270), b="CAPM")
C("2u2", "VNEG", (59.85, 57.35, 270))
C("100n", "+3V3A", (56.45, 57.35, 270))
C("100n", "+3V3A", (62.25, 57.35, 270))
C("100n", "+3V3A", (56.95, 46.45, 90))
C("1u", "LDOO", (58.55, 46.45, 90))
C("2u2", "+3V3A", (63.3, 60.6, 270))
R("470", "DAC_L", "OUT_L", (60.1, 60.6, 270))
R("470", "DAC_R", "OUT_R", (61.7, 60.6, 270))
C("2n2", "OUT_L", ("J6", "5"))
C("2n2", "OUT_R", ("J6", "2"))
R("47k", "XSMT", "GND", ("U4", "17"), "Muted while the S3 starts")

# ---- ADC, line-in ------------------------------------------------------------------------------------------------
ic("U3", "PCM1808", "VREF AGND VCC VDD DGND SCKI LRCK BCK DOUT MD0 MD1 FMT VINL VINR".split(), "Package_SO:TSSOP-14_4.4x5mm_P0.65mm", {
    "VCC": "+5VA", "VDD": "+3V3", "AGND": "GND", "DGND": "GND", "MD0": "GND", "MD1": "GND", "FMT": "GND", "VREF": "VREF",
    "SCKI": "MCLK", "LRCK": "LRCK", "BCK": "BCK", "DOUT": "ADC_DOUT", "VINL": "VIN_L", "VINR": "VIN_R"}, (49.5, 50.6, 180), "C55513")
C("100n", "+5VA", (54.95, 51.55, 0))
C("10u", "+5VA", ("U3", "3"))
C("100n", "VREF", (54.95, 53.1, 0))
C("10u", "VREF", ("U3", "1"))
C("100n", "+3V3", (54.95, 50, 0))
R("33", "ADC_DOUT", "ADC_OUT", (43.8, 49.15, 180))
for side, pin, jack in (("L", "13", "5"), ("R", "14", "2")):     # 2 Vrms becomes 2.8 Vp-p, below the ADC's 3 Vp-p
    C("10u", f"DIV_{side}", ("U3", pin), b=f"VIN_{side}")
    C("100p", f"DIV_{side}", ("U3", pin))
    R("12k", f"DIV_{side}", "GND", ("U3", pin))
    R("10k", f"IN_{side}", f"DIV_{side}", ("J7", jack))
    R("10k", f"IN_{side}", "GND", ("J7", jack), "Holds the input at ground for the plug detection")
R("1k", "LINE_SWITCH", "LINE_DETECT", ("J7", "4"), "Low without a plug, high with one (S3 pull-up)")

JACK = ["S", "R", "RSW", "TSW", "T"]
ic("J6", "LINE OUT", JACK, "aria:PJ-324M", {"S": "GND", "R": "OUT_R", "T": "OUT_L"}, (57.7, H, 180))
ic("J7", "LINE IN", JACK, "aria:PJ-324M", {"S": "GND", "R": "IN_R", "T": "IN_L", "TSW": "LINE_SWITCH"}, (45.6, H, 180))

# ---- touch springs, lights, display ------------------------------------------------------------------------
# In a row, close enough for a finger to reach the next one before it leaves the last: that makes swipes possible.
for i in range(4):
    ref = f"SW{i + 3}"
    PARTS[ref] = dict(kind="TOUCH", value=f"TOUCH {i + 1}", fp="aria:TOUCH_SPRING", nets={"1": f"TOUCH{i + 1}"},
                      at=(17.5 + 12 * i, 42.0, 0), lcsc="", note="Spring that presses against the lid")
for i, spot in enumerate((("U1", "39"), ("U1", "38"), ("U1", "7"), (20.25, 37.1, 180))):     # at the S3
    R("470", f"TOUCH{i + 1}_S3", f"TOUCH{i + 1}", spot)

# A row of side-shining lights along the front edge, 4.5 mm apart: they blend behind a diffuser. Odd number: one is in the centre.
# Data runs from right to left.
LIGHTS = 13
R("330", "LED_S3", "LED_D1", ("D1", "1"))
for i in range(LIGHTS):
    nets = {"VDD": "+5V" if i else "+5V_D1", "GND": "GND", "DIN": f"LED_D{i + 1}"}
    if i < LIGHTS - 1:
        nets["DOUT"] = f"LED_D{i + 2}"
    ic(f"D{i + 1}", "SK6812SIDE-A", ["DIN", "VDD", "DOUT", "GND"], "aria:LED_SIDE_4020", nets, (W / 2 + 4.5 * (LIGHTS // 2 - i), 1.5, 0), "C5378721")
    C("100n", nets["VDD"], (f"D{i + 1}", "2"))
# The first light runs on 4.3 V: at 5 V it would want 3.25 V for its data, too close to the S3's 3.3 V. It hands on enough for the rest.
two("D", "D23", "1N4148W", "Diode_SMD:D_SOD-123", "+5V_D1", "+5V", ("D1", "2"), "C81598")

# One status light per chip on the back edge, shining out of it; on when the pin is high
for ref, x, chip, pin, net in (("D21", 22.4, "S3", ("U1", "35"), "STATUS_S3"), ("D22", 25.3, "ESP32", ("U2", "26"), "STATUS_BT")):
    two("LED", ref, "LTST-S270KGKT", "aria:LED_SIDE_0603", "GND", net + "_A", (x, H - 1.0, 0), "C125113", "Status of the " + chip)
    R("1k", net, net + "_A", pin)

HDR = "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical"
ic("J8", "UART", ["GND", "TX", "RX", "3V3"], HDR, {"GND": "GND", "TX": "S3_TX", "RX": "S3_RX", "3V3": "+3V3"}, (2.4, 57.5, 0),
   note="Logs and flashing with a 3.3 V USB-serial adapter; not fitted")
# ---- display: 0.91 inch OLED module, 128 x 32, SSD1306 (38 x 12 x 2.6 mm) -----------------------------------------------
# Drawing of HS91L02W2C01. Its visible area is centred on the board; the module lies above the small parts. Pin 1 is GND, at the back.
ic("DS1", "OLED 0.91 module", ["GND", "VCC", "SCL", "SDA"], "aria:OLED_091_MODULE", {
    "GND": "GND", "VCC": "+3V3", "SCL": "SCL", "SDA": "SDA"}, (W / 2, 10.1, 0), note="Check the order of its pins: GND VCC SCL SDA")
R("4k7", "+3V3", "SDA", (22.0, 8.0, 90))
R("4k7", "+3V3", "SCL", (24.0, 8.0, 90))

# ---- spare pads for later: each chip has its own I2C bus, so that a restart of the ESP32 cannot block the display ------------
ic("J9", "SPARE S3", ["GND", "5V", "3V3", "SDA", "SCL", "IO14"], "aria:PADS_6", {
    "GND": "GND", "5V": "+5V", "3V3": "+3V3", "SDA": "SDA", "SCL": "SCL", "IO14": "S3_IO14"}, (27.0, 54.0, 0), note="Not fitted")
ic("J10", "SPARE ESP32", ["GND", "5V", "3V3", "SDA", "SCL", "IO27"], "aria:PADS_6", {
    "GND": "GND", "5V": "+5V", "3V3": "+3V3", "SDA": "BT_SDA", "SCL": "BT_SCL", "IO27": "BT_IO27"}, (27.0, 61.0, 0), note="Not fitted; SDA is IO32, SCL is IO33")

# ---- ambient light, for the brightness of lights and display: beside the display, behind the same window ------------------
ic("U8", "BH1750FVI", ["VCC", "ADDR", "GND", "SDA", "DVI", "SCL"], "aria:BH1750_WSOF6", {
    "VCC": "+3V3", "ADDR": "GND", "GND": "GND", "SDA": "SDA", "SCL": "SCL", "DVI": "LIGHT_DVI"}, (57.5, 10.1, 0), "C78960", "I2C address 0x23")
C("100n", "+3V3", ("U8", "1"))
R("1k", "+3V3", "LIGHT_DVI", ("U8", "5"), "With the capacitor: resets the sensor at power-on, as its datasheet asks")
C("100n", "LIGHT_DVI", ("U8", "5"))

# ---- board ------------------------------------------------------------------------------------------------------------
HOLES = [(4.0, 7.0), (W - 4.0, 7.0), (4.0, H - 4.0), (W - 4.0, H - 4.0)]     # M3, one in each corner
SCREW_HEAD = 6.0
# Cut-outs for the antennas, as on esp_click but with 3 mm of air on both sides; x, y, x, y
NOTCHES = [(0, 14.3, 6.5, 38.4), (W - 6.5, 14.3, W, 38.4)]
NOTCH_CLEAR = 5.0                          # neither copper nor parts on the arms within this distance of a cut-out

SPRING_CLEAR = 4.0         # no copper areas within this radius of a spring
SPRING_TRACKS = 3.2        # no tracks but its own within this radius
SPRING_ROOM = 3.4          # no parts within this radius

# Track widths; everything else 0.2. GND and +3V3 have a layer of their own.
WIDTHS = {"+5V_D1": 0.3, "GND": 0.3, "+3V3": 0.4, "+5V": 0.6, "VBUS": 0.6, "SW": 0.6, "+3V3_BT": 0.5, "+5VA": 0.3, "+3V3A": 0.3}

# More distance to other nets than the usual 0.15 for touch lines and analog audio.
QUIET = {n: 0.3 for n in ("TOUCH1", "TOUCH2", "TOUCH3", "TOUCH4", "IN_L", "IN_R", "DIV_L", "DIV_R", "OUT_L", "OUT_R")}
QUIET.update(TOUCH3=0.4, TOUCH4=0.5)       # these reach across the board, past fast lines

# ---- factory assembly: JLCPCB's Economic service, 2026-12-23 ---------------------------------------------------------
# It does not take the two ESP32 modules and has no PCM5102A; jacks, springs and display are quick by hand, fuse and buttons
# as well, which saves their fees (about $3 for every type of part that is not "basic" or "preferred").
FACTORY_SKIP = {"F1", "SW1", "SW2", "U1", "U2", "U4", "J6", "J7", "J8", "J9", "J10", "DS1", "SW3", "SW4", "SW5", "SW6"}
FACTORY_PART = {}                          # other part numbers than on the board, e.g. {"U4": ("PCM5100APWR", "C131154")}
# What JLCPCB's drawings are turned by, compared with KiCad's (their preview shows whether it is right)
FACTORY_TURN = {"SOT-23": 180, "TSSOP-": 270}
