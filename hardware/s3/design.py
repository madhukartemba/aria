"""The Aria S3 board as data: parts, connections and placement. generate.py draws it.

One board with bare chips: ESP32-S3-WROOM-1, ESP32-WROOM-32E, DAC, ADC, power, touch, light.
All sizes in mm; x to the right, y towards the back, seen from the top. Pins are named as in
KiCad's symbol libraries, from which generate.py takes the pin numbers.
"""

VERSION, DATE = "s3", "Dec 2026"
REVISION = 1                               # printed on the underside; count up when a changed board is ordered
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


LCSC = {"10": "C22859", "22": "C23345", "33": "C23140", "330": "C23138", "470": "C23179", "1k": "C21190", "4k7": "C23162", "5k1": "C23186",
        "10k": "C25804", "12k": "C22790", "22k": "C31850", "47k": "C25819", "100k": "C25803",
        "100p": "C14858", "2n2": "C1604", "10n": "C57112", "100n": "C14663", "1u": "C15849", "2u2": "C23630", "10u": "C15850", "22u": "C45783"}

# ---- USB-C: power, USB audio, flashing -------------------------------------------------------------
ic("J1", "USB-C", "Connector:USB_C_Receptacle_USB2.0_16P", "Connector_USB:USB_C_Receptacle_XKB_U262-16XN-4BVC11", {
    "VBUS": "VBUS", "GND": "GND", "SHIELD": "GND", "CC1": "CC1", "CC2": "CC2", "D+": "USB_P", "D-": "USB_N"},
   (14.6, H - 2.28, 0), "C319148", "U262-161N-4BVC11. Mouth 1.45 mm past the edge: level with the outside of a 1.5 mm wall")
R("5k1", "CC1", "GND", ("J1", "A5"))
R("5k1", "CC2", "GND", ("J1", "B5"))
R("10k", "CC1", "CC1_SENSE", ("J1", "A5"), "0.4 V: 0.5 A, 0.9 V: 1.5 A, 1.7 V: 3 A")
R("10k", "CC2", "CC2_SENSE", ("J1", "B5"))
ic("U6", "SRV05-4", "Power_Protection:SRV05-4", "Package_TO_SOT_SMD:SOT-23-6", {
    "IO1": "USB_N", "IO4": "USB_N", "IO2": "USB_P", "IO3": "USB_P", "VN": "GND", "VP": "VBUS"}, (14.6, H - 11.4, 90), "C85364",
   "USBLC6-2SC6 fits as well; this one has no extra fee at JLCPCB")
R("22", "USB_N", "USB_DM", ("U1", "13"))
R("22", "USB_P", "USB_DP", ("U1", "14"))
R("22k", "+5V", "5V_SENSE", ("U2", "6"))
R("12k", "5V_SENSE", "GND", ("U2", "6"), "5 V reads as 1.76 V")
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
    "IN": "+5VA", "EN": "+5VA", "GND": "GND", "OUT": "+3V3A"}, (67.0, 45.0, 0), "C2862740", "LP5907MFX-3.3 fits as well")
C("1u", "+5VA", ("U7", "1"))
C("1u", "+3V3A", ("U7", "5"), note="No more than 10 uF in total on +3V3A")

# ---- ESP32-S3: Wi-Fi, USB, audio ---------------------------------------------------------------------------
ic("U1", "ESP32-S3-WROOM-1-N16R8", "RF_Module:ESP32-S3-WROOM-1", "RF_Module:ESP32-S3-WROOM-1", {
    "3V3": "+3V3", "GND": "GND", "EN": "S3_EN", "IO0": "S3_BOOT", "USB_D-": "USB_DM", "USB_D+": "USB_DP",
    "TXD0": "S3_TX", "RXD0": "S3_RX",
    "IO4": "BCK_S3", "IO5": "LRCK_S3", "IO6": "DIN_S3", "IO18": "MCLK_S3", "IO39": "ADC_OUT", "IO48": "XSMT",
    "IO21": "BT_BCK", "IO38": "BT_WS", "IO47": "BT_RX_DATA", "IO13": "BT_TX_DATA",
    "IO9": "BT_UART_TX", "IO10": "BT_UART_RX", "IO11": "BT_EN", "IO12": "BT_BOOT",
    "IO15": "SDA", "IO16": "SCL",
    "IO40": "KNOB_A", "IO41": "KNOB_B", "IO42": "KNOB_PUSH", "IO17": "POWER_LIGHT",
    "IO1": "TOUCH1_S3", "IO2": "TOUCH2_S3", "IO7": "TOUCH3_S3", "IO8": "TOUCH4_S3", "IO3": "TOUCH5_S3", "IO14": "TOUCH6_S3"}, (13.2, 26.35, 90), "C2913202", "Antenna in the left cut-out")
C("10u", "+3V3", ("U1", "2"), note="TLV62569 allows 47 uF in total on 3.3 V")
C("100n", "+3V3", ("U1", "2"))
R("10k", "+3V3", "S3_EN", ("U1", "3"))
C("1u", "S3_EN", ("U1", "3"))
R("10k", "+3V3", "S3_BOOT", ("U1", "27"))
SW = "aria:BUTTON_SIDE"                                         # as on esp_click; pressed through the back wall
two("SW", "SW1", "RESET", SW, "S3_EN", "GND", (23.55, H - 1.6, 180), "C2910651", "YTS-A002-2")
two("SW", "SW2", "BOOT", SW, "S3_BOOT", "GND", (30.4, H - 1.6, 180), "C2910651", "YTS-A002-2")
R("33", "BCK_S3", "BCK", ("U1", "4"))
R("33", "LRCK_S3", "LRCK", ("U1", "5"))
R("33", "DIN_S3", "DAC_DIN", ("U1", "6"))
R("33", "MCLK_S3", "MCLK", ("U1", "11"))

# ---- ESP32: Bluetooth. The S3 programs it through UART0, EN and BOOT ------------------------------------------
two("FB", "FB2", "120 ohm bead", BEAD[0], "+3V3", "+3V3_BT", ("U2", "2"), BEAD[1])
ic("U2", "ESP32-WROOM-32E-N4", "RF_Module:ESP32-WROOM-32E", "RF_Module:ESP32-WROOM-32E", {
    "VDD": "+3V3_BT", "GND": "GND", "EN": "BT_EN", "IO0": "BT_BOOT", "RXD0/IO3": "BT_UART_TX", "TXD0/IO1": "BT_UART_RX",
    "IO26": "BT_BCK", "IO25": "BT_WS", "IO23": "BT_RX_DATA", "IO22": "BT_TX_DATA",
    "IO32": "OUT_DETECT", "IO33": "LINE_DETECT", "SENSOR_VP": "CC1_SENSE", "SENSOR_VN": "CC2_SENSE", "IO34": "5V_SENSE",
    "IO4": "LIGHT_IN", "IO21": "LIGHT_OUT", "IO27": "INDICATOR1", "IO2": "INDICATOR2", "IO16": "INDICATOR3", "IO17": "INDICATOR4", "IO18": "INDICATOR5", "IO19": "INDICATOR6", "IO14": "MIC_CLK_BT", "IO13": "MIC_DATA"}, (57.75, 26.35, 270), "C701341",
   "Antenna in the right cut-out")
C("10u", "+3V3_BT", ("U2", "2"))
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
    "VCC": "+5V_ADC", "VDD": "+3V3", "AGND": "GND", "DGND": "GND", "MD0": "GND", "MD1": "GND", "FMT": "GND", "VREF": "VREF",
    "SCKI": "MCLK", "LRCK": "LRCK", "BCK": "BCK", "DOUT": "ADC_DOUT", "VINL": "VIN_L", "VINR": "VIN_R"}, (49.5, 50.6, 180), "C55513")
C("100n", "+5V_ADC", (54.95, 51.55, 0))
C("10u", "+5V_ADC", ("U3", "3"))
# Against ripple on the 5 V below what a bead can stop: 10 ohm and 54 uF in front of the ADC (0.1 V drop).
R("10", "+5VA", "+5V_ADC", ("U3", "3"))
C("22u", "+5V_ADC", ("U3", "3"))
C("22u", "+5V_ADC", ("U3", "3"))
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
R("1k", "LINE_SWITCH", "LINE_DETECT", ("J7", "4"), "Low without a plug, high with one (ESP32 pull-up)")

R("4k7", "OUT_SWITCH", "OUT_DETECT", ("J6", "4"), "Like LINE_DETECT")
C("2u2", "OUT_DETECT", ("U2", "8"), note="Without a plug the music is on this line: keeps it from pulling the ESP32's pin below 0 V")
JACK = ["S", "R", "RSW", "TSW", "T"]
ic("J6", "LINE OUT", JACK, "aria:PJ-324M", {"S": "GND", "R": "OUT_R", "T": "OUT_L", "TSW": "OUT_SWITCH"}, (56.0, H, 180))
ic("J7", "LINE IN", JACK, "aria:PJ-324M", {"S": "GND", "R": "IN_R", "T": "IN_L", "TSW": "LINE_SWITCH"}, (43.7, H, 180))

# ---- touch springs, white lights, display ------------------------------------------------------------------------
# A cross: four in a row for sliding left and right, one above and one below their middle for up and down. All neighbours are about
# 11 mm apart, close enough for a finger to reach the next one before it leaves the last.
CROSS = [(W / 2 - 16.5, 41.5), (W / 2 - 5.5, 41.5), (W / 2 + 5.5, 41.5), (W / 2 + 16.5, 41.5), (W / 2, 31.7), (W / 2, 51.3)]   # ... up, down
TOUCHES = len(CROSS)
for i, spot in enumerate(CROSS):
    ref = f"SW{i + 3}"
    PARTS[ref] = dict(kind="TOUCH", value=f"TOUCH {i + 1}", fp="aria:TOUCH_SPRING", nets={"1": f"TOUCH{i + 1}"},
                      at=(*spot, 0), lcsc="", note="Spring that presses against the lid")
for i, pin in enumerate(("39", "38", "7", "12", "15", "22")):     # GPIO 1, 2, 7, 8, 3, 14
    R("470", f"TOUCH{i + 1}_S3", f"TOUCH{i + 1}", ("U1", pin))

WHITE = "LED_SMD:LED_0603_1608Metric"                          # KT-0603W, a basic part: no fee; shines upwards
# One light on the outer side of each jack, so that the two frame the pair; seen through a hole in the back wall: on while something is plugged in, or whatever the firmware likes
for ref, x, jack, pin, net in (("D21", W / 2, "line-in", ("U2", "26"), "LIGHT_IN"), ("D22", W - 6.8, "line-out", ("U2", "33"), "LIGHT_OUT")):
    two("LED", ref, "White", WHITE, "GND", net + "_A", (x, H - 1.65, 0), "C2290", "Beside " + jack)
    R("1k", net, net + "_A", pin)

HDR = "Connector_JST:JST_PH_S4B-PH-K_1x04_P2.00mm_Horizontal"      # 4.8 mm high; its mouth is level with the left edge
ic("J8", "UART", ["GND", "TX", "RX", "5V"], HDR, {"GND": "GND", "TX": "S3_TX", "RX": "S3_RX", "5V": "DEBUG_5V"}, (6.3, 57.5, 270),
   note="Logs and flashing with a USB-serial adapter: 5 V supply, 3.3 V signals; JST PH, soldered by hand")
# The adapter can power the board, through the fuse; with USB-C plugged in as well, nothing flows back into the adapter.
two("D", "D1", "B5819W", "Diode_SMD:D_SOD-123", "VBUS", "DEBUG_5V", (14.6, 60.8, 0), "C8598", "Cathode to VBUS")
# ---- display: 0.91 inch OLED module, 128 x 32, SSD1306 (38 x 12 x 2.6 mm) -----------------------------------------------
# Drawing of HS91L02W2C01. Its visible area is centred on the board; the module lies above the small parts. Pin 1 is GND, at the back.
ic("DS1", "OLED 0.91 module", ["GND", "VCC", "SCL", "SDA"], "aria:OLED_091_MODULE", {
    "GND": "GND", "VCC": "+3V3", "SCL": "SCL", "SDA": "SDA"}, (W / 2, 10.1, 0), note="Check the order of its pins: GND VCC SCL SDA")

R("4k7", "+3V3", "SDA", (12.7, 8.0, 0))
R("4k7", "+3V3", "SCL", (12.7, 10.0, 0))

# ---- ambient light, for the brightness of display and lights: at the front left corner, looks out of the side through a slit in the case -----------
ic("U8", "VEML7700-TR", ["SCL", "VDD", "GND", "SDA"], "aria:VEML7700_SIDE", {
    "SCL": "SCL", "VDD": "+3V3", "GND": "GND", "SDA": "SDA"}, (1.85, 8.0, 90), "C504893", "I2C address 0x10")
C("100n", "+3V3", ("U8", "2"))

# ---- power light beside the USB port ----------------------------------------------------------------------------------------
# On the S3, so that it also works without the ESP32: on when the pin is high, dark until the firmware fades it in.
two("LED", "D24", "White", WHITE, "GND", "POWER_LIGHT_A", (6.8, H - 1.65, 0), "C2290", "Power")
R("1k", "POWER_LIGHT", "POWER_LIGHT_A", ("U1", "10"))
# ---- six indicator lights, on the right for somebody in front of the device (small x), 4 mm apart so that they can be told apart, the last one in line with
# the power light at the back. The other half of the front edge stays free for a display in the case's front. They lie along the edge and shine upwards, each
# with its resistor behind it; on when the ESP32's pin is high. In the order in which the wires leave the ESP32, so that they need not cross ---
for i, use in enumerate(("Microphone", "Wi-Fi", "Bluetooth", "USB", "Line-in", "Group")):     # from left to right for that person
    x = 6.8 + 4 * (5 - i)
    color, code = ("Yellow", "C89811") if use == "Microphone" else ("White", "C2290")         # NCD0603Y2 is a "preferred" part: no fee either
    two("LED", f"D{25 + i}", color, WHITE, "GND", f"D{25 + i}_A", (x, 1.65, 0), code, use)
    R("1k", f"INDICATOR{i + 1}", f"D{25 + i}_A", (x, 3.3, 0))                                 # not further back: the screw head

# ---- microphone, for tuning the equalizer to the room later: on the ESP32, at the front right corner, hears through a hole in the board from below ------------
ic("U9", "SPH0641LM4H-1", "Sensor_Audio:SPH0641LU4H-1", "Sensor_Audio:Knowles_LGA-5_3.5x2.65mm", {
    "DATA": "MIC_DATA", "CLOCK": "MIC_CLK", "SEL": "GND", "GND": "GND", "VDD": "+3V3"}, (69.0, 7.1, 0), "C497724", "Do not wash the board or blow into the hole")
C("100n", "+3V3", ("U9", "5"))
R("33", "MIC_CLK_BT", "MIC_CLK", ("U2", "13"))

# ---- knob: four holes for wires to an EC11 encoder with push switch, held by its nut in the case; optional ---------------------------------
# The contacts close to ground; 10 k and 10 nF take the worst of their bounce, the S3's pulse counter filters the rest.
ic("J9", "KNOB", ["GND", "A", "B", "PUSH"], "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical", {
    "GND": "GND", "A": "KNOB_A", "B": "KNOB_B", "PUSH": "KNOB_PUSH"}, (24.5, 49.4, 0), note="Holes for wires, 3.3 V signals. The encoder's middle pin and the switch's other pin go to GND")
for i, net in enumerate(("KNOB_A", "KNOB_B", "KNOB_PUSH")):         # each beside its hole
    R("10k", "+3V3", net, (17.8, 51.94 + 2.54 * i, 0))
    C("10n", net, (21.0, 51.94 + 2.54 * i, 180))

# ---- test pads on the underside: bare copper, 1.5 mm, for a probe or a thin wire ------------------------------------------------
# label, net, position (seen from the top)
TEST = [("VBUS", "VBUS", 10.8, 61.6), ("D-", "USB_N", 14.8, 61.6), ("D+", "USB_P", 18.8, 61.6), ("GND", "GND", 22.8, 61.6),      # USB, near its lines
        ("5V", "+5V", 26.8, 61.6), ("3V3", "+3V3", 30.8, 61.6),                                                                # 4 mm apart: room for readable labels
        ("EN", "S3_EN", 10.8, 66.0), ("IO0", "S3_BOOT", 14.8, 66.0),                                                           # S3; TX and RX are on J8
        ("MCLK", "MCLK", 31.0, 55.8), ("BCK", "BCK", 35.0, 55.8), ("LRCK", "LRCK", 39.0, 55.8), ("DAC", "DAC_DIN", 43.0, 55.8),  # audio
        ("ADC", "ADC_OUT", 47.0, 55.8), ("GND", "GND", 51.0, 55.8), ("3V3A", "+3V3A", 67.5, 53.7), ("5VA", "+5VA", 67.5, 49.4),
        ("TX", "BT_UART_RX", 45.0, 32.3), ("RX", "BT_UART_TX", 49.0, 32.3), ("EN", "BT_EN", 53.0, 32.3), ("IO0", "BT_BOOT", 57.0, 32.3),  # ESP32
        ("GND", "GND", 61.0, 32.3)]
for i, (label, net, x, y) in enumerate(TEST):
    PARTS[f"TP{i + 1}"] = dict(kind="TP", value=label, fp="aria:TEST_PAD", nets={"1": net}, at=(x, y, 0), lcsc="", note="Bare pad")

# ---- board ------------------------------------------------------------------------------------------------------------
HOLES = [(7.2, 7.5), (W - 7.2, 7.5), (4.0, H - 6.5), (W - 4.0, H - 6.5)]     # M3, one in each corner
SCREW_HEAD = 6.0
# Cut-outs for the antennas, as on esp_click but with 3 mm of air on both sides; x, y, x, y
NOTCH_RADIUS = 1.5                         # of all corners of the cut-outs
NOTCHES = [(0, 14.3, 6.5, 38.4), (W - 6.5, 14.3, W, 38.4)]
KEEP_FLAT = (16.7, 4.9, 54.7, 16.9)       # no parts below the display module
NOTCH_CLEAR = 4.0                          # neither copper nor parts on the arms within this distance of a cut-out

SPRING_CLEAR = 3.5         # no copper areas within this radius of a spring
SPRING_TRACKS = 3.2        # no tracks but its own within this radius
SPRING_ROOM = 3.4          # no parts within this radius

# Track widths; everything else 0.2. GND and +3V3 have a layer of their own.
WIDTHS = {"+5V_ADC": 0.3, "GND": 0.3, "+3V3": 0.4, "+5V": 0.6, "VBUS": 0.6, "DEBUG_5V": 0.6, "SW": 0.6, "+3V3_BT": 0.5, "+5VA": 0.3, "+3V3A": 0.3}

# More distance to other nets than the usual 0.15 for touch lines and analog audio.
QUIET = {n: 0.3 for n in ("IN_L", "IN_R", "DIV_L", "DIV_R", "OUT_L", "OUT_R")}
QUIET.update({f"TOUCH{i + 1}": 0.6 for i in range(TOUCHES)})  # they reach across the board, past fast lines
QUIET |= {"LIGHT_IN_A": 0.4, "LIGHT_OUT_A": 0.4, "POWER_LIGHT_A": 0.4}     # dimmed by switching, and they pass the audio parts

# ---- factory assembly: JLCPCB's Economic service, 2026-12-23 ---------------------------------------------------------
# It does not take the two ESP32 modules; jacks, springs and display are quick by hand, fuse and buttons
# as well, which saves their fees (about $3 for every type of part that is not "basic" or "preferred").
FACTORY_SKIP = {"F1", "SW1", "SW2", "U1", "U2", "J6", "J7", "J8", "J9", "DS1", "SW3", "SW4", "SW5", "SW6", "SW7", "SW8"}
FACTORY_SKIP |= {f"TP{i + 1}" for i in range(len(TEST))}
# Other part numbers than on the board. U4: the same chip in another packing, to be pre-ordered there first (2 of C107671 and none of this one
# in stock on 2026-12-24). In stock and fits as well, but with more noise (100 instead of 112 dB): ("PCM5100APWR", "C131154")
FACTORY_PART = {"U4": ("PCM5102APW", "C1520792")}
# What JLCPCB's drawings are turned by, compared with KiCad's (their preview shows whether it is right)
FACTORY_TURN = {"SOT-23": 180, "TSSOP-": 270}
# Where their middle of a part lies, seen from KiCad's, before turning (mm): for them it is the middle of the pads. USB-C: compared by the
# holes of its legs. Light sensor: by its body, so that its four contacts lie within our pads.
FACTORY_SHIFT = {"USB_C_Receptacle_XKB_U262": (0, -1.386), "VEML7700_SIDE": (0, 0.5)}
