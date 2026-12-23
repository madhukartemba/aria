"""Aria v2 as data: parts, connections and placement. generate.py draws it.

One board with bare chips: ESP32-S3-WROOM-1, ESP32-WROOM-32E, DAC, ADC, power, touch, light.
All sizes in mm; x to the right, y towards the back, seen from the top. Pins are named as in
KiCad's symbol libraries, from which generate.py takes the pin numbers.
"""

VERSION, DATE = "v2", "Dec 2026"
W, H = 58.0, 67.0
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
        "220p": "C27675", "2n2": "C33353", "100n": "C14663", "1u": "C15849", "2u2": "C23630", "10u": "C15850", "22u": "C45783"}

# ---- USB-C: power, USB audio, flashing -------------------------------------------------------------
ic("J1", "USB-C", "Connector:USB_C_Receptacle_USB2.0_16P", "Connector_USB:USB_C_Receptacle_GCT_USB4110", {
    "VBUS": "VBUS", "GND": "GND", "SHIELD": "GND", "CC1": "CC1", "CC2": "CC2", "D+": "USB_P", "D-": "USB_N"},
   (14.6, H - 3.68, 0), "C5143397", "Same connector as on ir_hub V3 and esp_click")
R("5k1", "CC1", "GND", ("J1", "A5"))
R("5k1", "CC2", "GND", ("J1", "B5"))
ic("U6", "USBLC6-2SC6", "Power_Protection:USBLC6-2SC6", "Package_TO_SOT_SMD:SOT-23-6", {
    "I/O1": "USB_N", "I/O2": "USB_P", "GND": "GND", "VBUS": "VBUS"}, (14.6, 55.6, 90), "C7519")
R("22", "USB_N", "USB_DM", ("U1", "13"))
R("22", "USB_P", "USB_DP", ("U1", "14"))
two("F", "F1", "2 A polyfuse", "Fuse:Fuse_1812_4532Metric", "VBUS", "+5V", (22.6, 55.4, 0), "C21010")

# ---- 3.3 V for everything digital ----------------------------------------------------------------------
ic("U5", "TLV62569DBV", "Regulator_Switching:TLV62569DBV", "Package_TO_SOT_SMD:SOT-23-5", {
    "VIN": "+5V", "EN": "+5V", "GND": "GND", "SW": "SW", "FB": "FB"}, (4.6, 36.0, 180), "C141836")
two("L", "L1", "2.2 uH", "Inductor_SMD:L_Sunlord_SWPA4030S", "SW", "+3V3", (10.4, 35.6, 0), "C36409")
C("10u", "+5V", ("U5", "4"))
C("100n", "+5V", ("U5", "4"))
C("22u", "+3V3", ("L1", "2"))
R("100k", "+3V3", "FB", ("U5", "5"))
R("22k", "FB", "GND", ("U5", "5"), "3.33 V")

# ---- quiet supply for the audio chips -------------------------------------------------------------------
BEAD = ("Inductor_SMD:L_0603_1608Metric", "C14709")
two("FB", "FB1", "120 ohm bead", BEAD[0], "+5V", "+5VA", ("U7", "1"), BEAD[1])
ic("U7", "LP5907-3.3", "Regulator_Linear:LP5907MFX-3.3", "Package_TO_SOT_SMD:SOT-23-5", {
    "IN": "+5VA", "EN": "+5VA", "GND": "GND", "OUT": "+3V3A"}, (55.2, 31.0, 0), "C80670")
C("1u", "+5VA", ("U7", "1"))
C("1u", "+3V3A", ("U7", "5"), note="No more than 10 uF in total on +3V3A")

# ---- ESP32-S3: Wi-Fi, USB, audio ---------------------------------------------------------------------------
ic("U1", "ESP32-S3-WROOM-1-N16R8", "RF_Module:ESP32-S3-WROOM-1", "RF_Module:ESP32-S3-WROOM-1", {
    "3V3": "+3V3", "GND": "GND", "EN": "S3_EN", "IO0": "S3_BOOT", "USB_D-": "USB_DM", "USB_D+": "USB_DP",
    "TXD0": "S3_TX", "RXD0": "S3_RX",
    "IO4": "BCK_S3", "IO5": "LRCK_S3", "IO6": "DIN_S3", "IO18": "MCLK_S3", "IO39": "ADC_OUT", "IO48": "XSMT", "IO3": "LINE_DETECT",
    "IO21": "BT_BCK", "IO38": "BT_WS", "IO47": "BT_RX_DATA", "IO13": "BT_TX_DATA",
    "IO9": "BT_UART_TX", "IO10": "BT_UART_RX", "IO11": "BT_EN", "IO12": "BT_BOOT",
    "IO15": "SDA", "IO16": "SCL", "IO17": "LED_S3",
    "IO1": "TOUCH1_S3", "IO2": "TOUCH2_S3", "IO7": "TOUCH3_S3", "IO8": "TOUCH4_S3",
    "IO41": "LED_PLAY", "IO42": "LED_WIFI"}, (6.7, 17.5, 90), "C2913202", "Antenna over the left edge")
C("22u", "+3V3", ("U1", "2"))
C("100n", "+3V3", ("U1", "2"))
R("10k", "+3V3", "S3_EN", ("U1", "3"))
C("1u", "S3_EN", ("U1", "3"))
R("10k", "+3V3", "S3_BOOT", ("U1", "27"))
SW = "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A"
two("SW", "SW1", "RESET", SW, "S3_EN", "GND", (4.6, 44.2, 0), "C318884")
two("SW", "SW2", "BOOT", SW, "S3_BOOT", "GND", (12.5, 44.2, 0), "C318884")
R("33", "BCK_S3", "BCK", ("U1", "4"))
R("33", "LRCK_S3", "LRCK", ("U1", "5"))
R("33", "DIN_S3", "DAC_DIN", ("U1", "6"))
R("33", "MCLK_S3", "MCLK", ("U1", "11"))

# ---- ESP32: Bluetooth. The S3 programs it through UART0, EN and BOOT ------------------------------------------
two("FB", "FB2", "120 ohm bead", BEAD[0], "+3V3", "+3V3_BT", ("U2", "2"), BEAD[1])
ic("U2", "ESP32-WROOM-32E-N4", "RF_Module:ESP32-WROOM-32E", "RF_Module:ESP32-WROOM-32E", {
    "VDD": "+3V3_BT", "GND": "GND", "EN": "BT_EN", "IO0": "BT_BOOT", "RXD0/IO3": "BT_UART_TX", "TXD0/IO1": "BT_UART_RX",
    "IO26": "BT_BCK", "IO25": "BT_WS", "IO23": "BT_RX_DATA", "IO22": "BT_TX_DATA"}, (51.25, 17.5, 270), "C701341",
   "Antenna over the right edge")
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
   (53.55, 39.4, 90), "C107671", "PCM5102, PCM5101A and PCM5100A fit as well")
# Placed by hand in the order of the pins, live pad towards the chip: the charge pump (CAPP, CAPM, VNEG)
# must not run along the outputs, which leave between C13 and C15.
C("2u2", "CAPP", (51.65, 44.85, 270), b="CAPM")
C("2u2", "VNEG", (53.35, 44.85, 270))
C("100n", "+3V3A", (49.95, 44.85, 270))
C("100n", "+3V3A", (55.75, 44.85, 270))
C("100n", "+3V3A", (50.45, 33.95, 90))
C("1u", "LDOO", (52.05, 33.95, 90))
C("2u2", "+3V3A", (56.8, 48.1, 270))
R("470", "DAC_L", "OUT_L", (53.6, 48.1, 270))
R("470", "DAC_R", "OUT_R", (55.2, 48.1, 270))
C("2n2", "OUT_L", ("J6", "5"))
C("2n2", "OUT_R", ("J6", "2"))
R("47k", "XSMT", "GND", ("U4", "17"), "Muted while the S3 starts")

# ---- ADC, line-in ------------------------------------------------------------------------------------------------
ic("U3", "PCM1808", "VREF AGND VCC VDD DGND SCKI LRCK BCK DOUT MD0 MD1 FMT VINL VINR".split(), "Package_SO:TSSOP-14_4.4x5mm_P0.65mm", {
    "VCC": "+5VA", "VDD": "+3V3", "AGND": "GND", "DGND": "GND", "MD0": "GND", "MD1": "GND", "FMT": "GND", "VREF": "VREF",
    "SCKI": "MCLK", "LRCK": "LRCK", "BCK": "BCK", "DOUT": "ADC_DOUT", "VINL": "VIN_L", "VINR": "VIN_R"}, (43.0, 38.1, 180), "C55513")
C("100n", "+5VA", (48.45, 39.05, 0))
C("10u", "+5VA", ("U3", "3"))
C("100n", "VREF", (48.45, 40.6, 0))
C("10u", "VREF", ("U3", "1"))
C("100n", "+3V3", (48.45, 37.5, 0))
R("33", "ADC_DOUT", "ADC_OUT", (37.3, 36.65, 180))
for side, pin, jack in (("L", "13", "5"), ("R", "14", "2")):     # 2 Vrms becomes 2.8 Vp-p, below the ADC's 3 Vp-p
    C("10u", f"DIV_{side}", ("U3", pin), b=f"VIN_{side}")
    C("220p", f"DIV_{side}", ("U3", pin))
    R("12k", f"DIV_{side}", "GND", ("U3", pin))
    R("10k", f"IN_{side}", f"DIV_{side}", ("J7", jack))
    R("10k", f"IN_{side}", "GND", ("J7", jack), "Holds the input at ground for the plug detection")
R("1k", "LINE_SWITCH", "LINE_DETECT", ("J7", "4"), "Low without a plug, high with one (S3 pull-up)")

JACK = ["S", "R", "RSW", "TSW", "T"]
ic("J6", "LINE OUT", JACK, "aria:PJ-324M", {"S": "GND", "R": "OUT_R", "T": "OUT_L"}, (51.6, H, 180))
ic("J7", "LINE IN", JACK, "aria:PJ-324M", {"S": "GND", "R": "IN_R", "T": "IN_L", "TSW": "LINE_SWITCH"}, (37.2, H, 180))

# ---- touch springs or buttons, lights, display ------------------------------------------------------------------------
# Each position takes a spring (its own hole) or a 6 x 6 mm button: both on the same S3 pin.
for i, (x, y, rot) in enumerate([(23.5, 31.6, 0), (34.5, 31.6, 180), (23.5, 44.6, 0), (34.5, 44.6, 180)]):
    ref = f"SW{i + 3}"
    PARTS[ref] = dict(kind="TOUCH", value=f"TOUCH {i + 1}", fp="aria:TOUCH_OR_BUTTON", nets={"1": f"TOUCH{i + 1}", "2": "GND"},
                      at=(x, y, rot), lcsc="", note="Spring or 6 x 6 mm button")
for i, spot in enumerate((("U1", "39"), ("U1", "38"), ("U1", "7"), (13.75, 28.25, 180))):     # at the S3
    R("470", f"TOUCH{i + 1}_S3", f"TOUCH{i + 1}", spot)

LED = ("WS2812B-2020", ["DOUT", "VSS", "DIN", "VDD"], "LED_SMD:LED_WS2812B-2020_PLCC4_2.0x2.0mm")
R("330", "LED_S3", "LED_D1", ("D1", "3"))
for i in range(3):                                             # as on ir_hub V3; the data runs from right to left
    nets = {"VDD": "+5V", "VSS": "GND", "DIN": f"LED_D{i + 1}"}
    if i < 2:
        nets["DOUT"] = f"LED_D{i + 2}"
    ic(f"D{i + 1}", *LED, nets, (34.0 - 5 * i, 2.3, 0), "C965555")
    C("100n", "+5V", (f"D{i + 1}", "4"))

two("LED", "D4", "Playing", "LED_SMD:LED_0603_1608Metric", "GND", "LED_PLAY_A", ("U1", "34"), "C2286", "Status, inside the case")
two("LED", "D5", "Wi-Fi", "LED_SMD:LED_0603_1608Metric", "GND", "LED_WIFI_A", ("U1", "35"), "C2286", "Status, inside the case")
R("1k", "LED_PLAY", "LED_PLAY_A", ("U1", "34"))
R("1k", "LED_WIFI", "LED_WIFI_A", ("U1", "35"))

HDR = "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical"
ic("J8", "UART", ["GND", "TX", "RX", "3V3"], HDR, {"GND": "GND", "TX": "S3_TX", "RX": "S3_RX", "3V3": "+3V3"}, (2.6, 50.6, 90),
   note="Logs and flashing with a 3.3 V USB-serial adapter; not fitted")
ic("J9", "I2C / DISPLAY", ["GND", "VCC", "SCL", "SDA"], HDR, {"GND": "GND", "VCC": "+3V3", "SCL": "SCL", "SDA": "SDA"}, (25.2, 14.0, 90),
   note="Optional OLED or light sensor; not fitted")
R("4k7", "+3V3", "SDA", ("J9", "4"))
R("4k7", "+3V3", "SCL", ("J9", "3"))

# ---- board ------------------------------------------------------------------------------------------------------------
HOLES = [(14.0, 4.0), (44.0, 4.0), (3.8, 62.8), (25.2, 62.8)]     # M3; the jacks' nuts hold the right rear
SCREW_HEAD = 6.0

SPRING_CLEAR = 4.0         # no copper areas within this radius of a spring
SPRING_TRACKS = 3.2        # no tracks but its own within this radius
SPRING_ROOM = 3.4          # no parts within this radius

# Track widths; everything else 0.2. GND and +3V3 have a layer of their own.
WIDTHS = {"GND": 0.3, "+3V3": 0.4, "+5V": 0.6, "VBUS": 0.6, "SW": 0.6, "+3V3_BT": 0.5, "+5VA": 0.3, "+3V3A": 0.3}

# More distance to other nets than the usual 0.15 for touch lines and analog audio.
QUIET = {n: 0.3 for n in ("TOUCH1", "TOUCH2", "TOUCH3", "TOUCH4", "IN_L", "IN_R", "DIV_L", "DIV_R", "OUT_L", "OUT_R")}
QUIET.update(TOUCH2=0.4, TOUCH4=0.45)       # the two that cross the board next to the audio lines
