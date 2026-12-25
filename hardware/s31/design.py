"""Aria on one ESP32-S31 as data: parts, connections and placement. generate.py draws it.

One ESP32-S31-WROOM-1 does what the ESP32-S3 and the ESP32 of hardware/s3 did together. The audio chips take the place of the second module.
All sizes in mm; x to the right, y towards the back, seen from the top. Pins are named as in
KiCad's symbol libraries, from which generate.py takes the pin numbers.
"""

VERSION, DATE = "s31", "Dec 2026"
REVISION = 1                               # printed on the underside; count up when a changed board is ordered
W, H = 62.0, 56.0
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


LCSC = {"0": "C21189", "1": "C22936", "10": "C22859", "22": "C23345", "33": "C23140", "100": "C22775", "330": "C23138", "470": "C23179", "1k": "C21190", "4k7": "C23162", "5k1": "C23186",
        "10k": "C25804", "12k": "C22790", "22k": "C31850", "47k": "C25819", "100k": "C25803",
        "100p": "C14858", "2n2": "C1604", "10n": "C57112", "100n": "C14663", "1u": "C15849", "2u2": "C23630", "10u": "C15850", "22u": "C45783"}

# ---- USB-C: power, USB audio, flashing -------------------------------------------------------------
ic("J1", "USB-C", "Connector:USB_C_Receptacle_USB2.0_16P", "Connector_USB:USB_C_Receptacle_XKB_U262-16XN-4BVC11", {
    "VBUS": "VBUS", "GND": "GND", "SHIELD": "GND", "CC1": "CC1", "CC2": "CC2", "D+": "USB_P", "D-": "USB_N"},
   (14.15, H - 2.28, 0), "C319148", "U262-161N-4BVC11. Mouth 1.45 mm past the edge: level with the outside of a 1.5 mm wall")
R("5k1", "CC1", "GND", ("J1", "A5"))
R("5k1", "CC2", "GND", ("J1", "B5"))
R("10k", "CC1", "CC1_SENSE", ("J1", "A5"), "0.4 V: 0.5 A, 0.9 V: 1.5 A, 1.7 V: 3 A")
R("10k", "CC2", "CC2_SENSE", ("J1", "B5"))
# The S31's USB is High-Speed (480 Mbit/s), the S3 board's was Full-Speed. Same protection chip, but only one of its channels on each line: 3.5 pF instead of 7.
# The other two stay open. Not for CC1 and CC2: their diodes to VBUS would pull CC down before the charger turns VBUS on.
ic("U6", "SRV05-4", "Power_Protection:SRV05-4", "Package_TO_SOT_SMD:SOT-23-6", {
    "IO2": "USB_N", "IO3": "USB_P", "VN": "GND", "VP": "VBUS"}, (14.85, H - 10.5, 0), "C85364", "A preferred part at JLCPCB: no fee. USBLC6-2SC6 fits as well")
# Espressif asks for places for series resistors: 0 ohm for now. Behind the protection chip rather than at the module: there they would cost two more changes of layer.
R("0", "USB_N", "USB_DM", (14.0, H - 13.72, 90))
R("0", "USB_P", "USB_DP", (15.7, H - 13.72, 90))
R("22k", "+5V", "5V_SENSE", ("U1", "33"))
R("10k", "5V_SENSE", "GND", ("U1", "33"), "5 V reads as 1.56 V, 5.5 V as 1.72 V: the S31's ADC ends at about 2 V")
two("F", "F1", "2 A polyfuse", "Fuse:Fuse_1812_4532Metric", "VBUS", "+5V", (22.1, H - 12.47, 90), "C21010", "Upright: beside it are the legs of the optical output's LED")

# ---- 3.3 V for everything digital ----------------------------------------------------------------------
ic("U5", "TLV62569DBV", "Regulator_Switching:TLV62569DBV", "Package_TO_SOT_SMD:SOT-23-5", {
    "VIN": "+5V", "EN": "+5V", "GND": "GND", "SW": "SW", "FB": "FB"}, (17.0, 38.6, 180), "C141836")
two("L", "L1", "2.2 uH", "Inductor_SMD:L_Sunlord_SWPA4030S", "SW", "+3V3", (22.8, 38.2, 0), "C36409")
C("10u", "+5V", ("U5", "4"))
C("100n", "+5V", ("U5", "4"))
C("22u", "+3V3", ("L1", "2"))
R("100k", "+3V3", "FB", ("U5", "5"))
R("22k", "FB", "GND", ("U5", "5"), "3.33 V")

# ---- quiet supply for the audio chips -------------------------------------------------------------------
BEAD = ("Inductor_SMD:L_0603_1608Metric", "C14709")
two("FB", "FB1", "120 ohm bead", BEAD[0], "+5V", "+5VA", ("U7", "1"), BEAD[1])
ic("U7", "TPS7A2033", "Regulator_Linear:LP5907MFX-3.3", "Package_TO_SOT_SMD:SOT-23-5", {
    "IN": "+5VA", "EN": "+5VA", "GND": "GND", "OUT": "+3V3A"}, (58.6, 13.5, 0), "C2862740", "LP5907MFX-3.3 fits as well")
C("1u", "+5VA", ("U7", "1"))
C("1u", "+3V3A", ("U7", "5"), note="No more than 10 uF in total on +3V3A")

# ---- ESP32-S31: Wi-Fi, Bluetooth, USB, audio, everything ------------------------------------------------------------
# Pin names of the module, 1 to 61 (datasheet v0.5, table 3-1). 42 to 61 are underneath. DM and DP are the High-Speed USB.
S31 = ("GND 3V3 EN IO2 IO3 IO4 IO5 IO0 IO1 IO6 IO7 IO35 IO33 IO34 IO20 IO21 IO22 IO23 IO24 IO25 IO36 IO37 IO38 IO39 IO40 IO60 "
       "IO61 IO42 IO43 IO44 IO45 IO46 IO47 IO54 IO55 RX0 TX0 IO56 IO57 GND GND "
       "IO8 IO9 IO10 IO11 IO12 IO13 IO14 IO15 IO16 IO17 IO18 IO19 DM DP IO48 IO49 IO50 IO51 IO52 IO53").split()
# Turned so that the antenna looks out of the left side, the pins 1 to 14 face the back, 15 to 26 the audio chips and 27 to 40 the front.
# Every signal but USB, touch, ADC, UART and BOOT can be on any pin: chosen so that the wires need not cross.
ic("U1", "ESP32-S31-WROOM-1-N16R16V", S31, "aria:ESP32-S31-WROOM-1", {
    "3V3": "+3V3", "GND": "GND", "EN": "EN", "IO61": "BOOT", "DM": "USB_DM", "DP": "USB_DP", "TX0": "TX", "RX0": "RX",
    "IO33": "JTAG_N", "IO34": "JTAG_P",                                                                              # USB serial/JTAG: second way in, on test pads
    "IO37": "BCK_MCU", "IO38": "LRCK_MCU", "IO39": "DIN_MCU", "IO40": "MCLK_MCU", "IO25": "ADC_OUT", "IO7": "XSMT",  # I2S1, clock from the APLL
    "IO24": "MIC_CLK_MCU", "IO23": "MIC_DATA",                                                                       # I2S0: only that one can receive PDM
    "IO22": "KNOB_A", "IO21": "KNOB_B", "IO20": "KNOB_PUSH",
    "IO56": "SCL", "IO57": "SDA", "IO43": "CC1_SENSE", "IO45": "CC2_SENSE", "IO47": "5V_SENSE",                      # ADC1
    "IO35": "LINE_DETECT", "IO6": "OUT_DETECT", "IO4": "LIGHT4_R", "IO3": "LIGHT4_G", "IO2": "LIGHT4_B",
    "IO46": "LIGHT1_R", "IO44": "LIGHT1_G", "IO42": "LIGHT1_B", "IO51": "LIGHT2_R", "IO54": "LIGHT2_G", "IO50": "LIGHT2_B",   # any pin can dim a light
    "IO53": "LIGHT3_R", "IO52": "LIGHT3_G", "IO55": "LIGHT3_B", "IO0": "OPTICAL",
    "IO12": "TOUCH1_MCU", "IO13": "TOUCH2_MCU", "IO8": "TOUCH3_MCU", "IO10": "TOUCH4_MCU", "IO11": "TOUCH5_MCU", "IO9": "TOUCH6_MCU"},
   (15.65, 18.35, 90), note="Antenna in the left cut-out. Not at JLCPCB on 2026-12-24, DigiKey has it")
C("22u", "+3V3", ("U1", "2"), note="TLV62569 allows 47 uF in total on 3.3 V")
C("100n", "+3V3", ("U1", "2"))
R("10k", "+3V3", "EN", ("U1", "3"))
C("1u", "EN", ("U1", "3"))
R("10k", "+3V3", "BOOT", ("U1", "27"))
# Only to rescue a board after a bad update, so inside the case, pressed from the top. A basic part: no fee. Its pads 1 are joined inside, and so are its pads 2.
SW = "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A"
two("SW", "SW1", "RESET", SW, "EN", "GND", (58.25, 19.0, 90), "C318884", "TS-1187A-B-A-B")
two("SW", "SW2", "BOOT", SW, "BOOT", "GND", (58.25, 28.2, 90), "C318884", "TS-1187A-B-A-B")
R("33", "BCK_MCU", "BCK", ("U1", "22"))
R("33", "LRCK_MCU", "LRCK", ("U1", "23"))
R("33", "DIN_MCU", "DAC_DIN", ("U1", "24"))
R("33", "MCLK_MCU", "MCLK", ("U1", "25"))

# ---- DAC, line-out --------------------------------------------------------------------------------------------
ic("U4", "PCM5102A", "Audio:PCM5102A", "Package_SO:TSSOP-20_4.4x6.5mm_P0.65mm", {
    "CPVDD": "+3V3A", "AVDD": "+3V3A", "DVDD": "+3V3A", "CPGND": "GND", "AGND": "GND", "DGND": "GND",
    "DEMP": "GND", "FLT": "GND", "SCK": "GND", "FMT": "GND", "CAPP": "CAPP", "CAPM": "CAPM", "VNEG": "VNEG", "LDOO": "LDOO",
    "OUTL": "DAC_L", "OUTR": "DAC_R", "BCK": "BCK", "DIN": "DAC_DIN", "LRCK": "LRCK", "XSMT": "XSMT"},
   (51.05, 16.4, 90), "C107671", "PCM5102, PCM5101A and PCM5100A fit as well")
# Placed by hand in the order of the pins, live pad towards the chip: the charge pump (CAPP, CAPM, VNEG)
# must not run along the outputs, which leave between C10 and C12.
C("2u2", "CAPP", (49.15, 21.85, 270), b="CAPM")
C("2u2", "VNEG", (50.85, 21.85, 270))
C("100n", "+3V3A", (47.45, 21.85, 270))
C("100n", "+3V3A", (53.25, 21.85, 270))
C("100n", "+3V3A", (48.35, 10.95, 90))
C("1u", "LDOO", (49.9, 10.95, 90))
C("2u2", "+3V3A", (54.3, 25.1, 270))
C("2u2", "+3V3A", (45.85, 23.6, 270), note="For CPVDD: the charge pump takes its current in pulses")
C("2u2", "+3V3A", (46.8, 10.95, 90), note="For DVDD")
R("470", "DAC_L", "OUT_L", (51.1, 25.1, 270))
R("470", "DAC_R", "OUT_R", (52.7, 25.1, 270))
C("2n2", "OUT_L", ("J6", "5"))
C("2n2", "OUT_R", ("J6", "2"))
R("47k", "XSMT", "GND", ("U4", "17"), "Muted while the S31 starts")

# ---- ADC, line-in ------------------------------------------------------------------------------------------------
ic("U3", "PCM1808", "VREF AGND VCC VDD DGND SCKI LRCK BCK DOUT MD0 MD1 FMT VINL VINR".split(), "Package_SO:TSSOP-14_4.4x5mm_P0.65mm", {
    "VCC": "+5V_ADC", "VDD": "+3V3", "AGND": "GND", "DGND": "GND", "MD0": "GND", "MD1": "GND", "FMT": "GND", "VREF": "VREF",
    "SCKI": "MCLK", "LRCK": "LRCK", "BCK": "BCK", "DOUT": "ADC_DOUT", "VINL": "VIN_L", "VINR": "VIN_R"}, (40.5, 15.1, 180), "C55513")
C("100n", "+5V_ADC", (45.95, 16.05, 0))
C("10u", "+5V_ADC", ("U3", "3"))
# Against ripple on the 5 V below what a bead can stop: 10 ohm and 54 uF in front of the ADC (0.1 V drop).
R("10", "+5VA", "+5V_ADC", ("U3", "3"))
C("22u", "+5V_ADC", ("U3", "3"))
C("22u", "+5V_ADC", ("U3", "3"))
C("100n", "VREF", (45.95, 17.6, 0))
C("10u", "VREF", (45.5, 20.25, 270))
C("100n", "+3V3", (45.95, 14.5, 0))
C("2u2", "+3V3", ("U3", "4"), note="TI recommends 10 uF, but the TLV62569 allows only 47 uF in total on 3.3 V")
R("33", "ADC_DOUT", "ADC_OUT", (34.6, 13.65, 180))
for side, pin, jack in (("L", "13", "5"), ("R", "14", "2")):     # 2 Vrms becomes 2.6 Vp-p, below the ADC's 3 Vp-p
    C("10u", f"DIV_{side}", ("U3", pin), b=f"VIN_{side}")
    C("100p", f"DIV_{side}", ("U3", pin))
    R("10k", f"DIV_{side}", "GND", ("U3", pin), "S3 board: 12k. The ADC clips at 0.6 x its supply; 2 Vrms still fit at 4.3 V")
    R("10k", f"IN_{side}", f"DIV_{side}", ("J7", jack))
    R("10k", f"IN_{side}", "GND", ("J7", jack), "Holds the input at ground for the plug detection")
R("1k", "LINE_SWITCH", "LINE_DETECT", ("J7", "4"), "Low without a plug, high with one (pull-up of the S31)")

R("4k7", "OUT_SWITCH", "OUT_DETECT", ("J6", "4"), "Like LINE_DETECT")
C("2u2", "OUT_DETECT", ("J6", "4"), note="Without a plug the music is on this line: keeps it from pulling the pin below 0 V")
JACK = ["S", "R", "RSW", "TSW", "T"]
# Side by side, 11.7 mm from middle to middle, so that the three lights on the back can mirror each other: plugs up to 11 mm thick fit beside each other.
ic("J6", "LINE OUT", JACK, "aria:PJ-324M", {"S": "GND", "R": "OUT_R", "T": "OUT_L", "TSW": "OUT_SWITCH"}, (50.55, H, 180))
ic("J7", "LINE IN", JACK, "aria:PJ-324M", {"S": "GND", "R": "IN_R", "T": "IN_L", "TSW": "LINE_SWITCH"}, (38.85, H, 180))

# ---- touch springs, white lights, display ------------------------------------------------------------------------
# A cross: four in a row for sliding left and right, one above and one below their middle for up and down. All neighbours are about
# 11 mm apart, close enough for a finger to reach the next one before it leaves the last. "Down" is 3 mm nearer to the row than "up":
# that makes room for the sockets.
CROSS = [(W / 2 - 16.5, 31.8), (W / 2 - 5.5, 31.8), (W / 2 + 5.5, 31.8), (W / 2 + 16.5, 31.8), (W / 2, 21.8), (W / 2, 38.6)]   # ... up, down
TOUCHES = len(CROSS)
for i, spot in enumerate(CROSS):
    ref = f"SW{i + 3}"
    PARTS[ref] = dict(kind="TOUCH", value=f"TOUCH {i + 1}", fp="aria:TOUCH_SPRING", nets={"1": f"TOUCH{i + 1}"},
                      at=(*spot, 0), lcsc="", note="Plain spring, 5 mm wide, between this pad and the lid; not soldered")
for i, pin in enumerate(("46", "47", "42", "44", "45", "43")):     # GPIO 12, 13, 8, 10, 11, 9: in this order the lines need not cross (TOUCH_LINES)
    R("470", f"TOUCH{i + 1}_MCU", f"TOUCH{i + 1}", ("U1", pin) if i else (18.75, 30.2, 270))      # the first one by hand: away from the converter

HDR = "Connector_JST:JST_PH_S4B-PH-K_1x04_P2.00mm_Horizontal"      # 4.8 mm high; its mouth is level with the left edge
ic("J8", "UART", ["GND", "TX", "RX", "5V"], HDR, {"GND": "GND", "TX": "TX", "RX": "RX", "5V": "DEBUG_5V"}, (6.3, 37.1, 270),
   note="Logs and flashing with a USB-serial adapter: 5 V supply, 3.3 V signals; JST PH, soldered by hand")
# The adapter can power the board, through the fuse; with USB-C plugged in as well, nothing flows back into the adapter.
two("D", "D1", "B5819W", "Diode_SMD:D_SOD-123", "VBUS", "DEBUG_5V", (11.0, 43.3, 90), "C8598", "Cathode to VBUS")
# ---- display: 0.91 inch OLED module, 128 x 32, SSD1306 (38 x 12 x 2.6 mm) -----------------------------------------------
# It stands upright in the front of the case, before the board's edge, and hangs on four short wires: here are only their holes, near the end of the display with its pins.
ic("DS1", "OLED 0.91 module", ["GND", "VCC", "SCL", "SDA"], "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical", {
    "GND": "GND", "VCC": "+3V3", "SCL": "SCL", "SDA": "SDA"}, (41.9, 1.9, 90), note="Holes for wires. Check the order of the display's pins: GND VCC SCL SDA")

FP_R4 = "Resistor_SMD:R_0402_1005Metric"
for net, x in (("SDA", 36.2), ("SCL", 35.25)):
    _n["R"] += 1
    two("R", f"R{_n['R']}", "4k7", FP_R4, "+3V3", net, (x, 5.75, 270), "C25900", "0402")

# ---- ambient light, for the brightness of display and lights: at the front, looks out of the left side through a hole in the case -----------
ic("U8", "VEML7700-TR", ["SCL", "VDD", "GND", "SDA"], "aria:VEML7700_SIDE", {
    "SCL": "SCL", "VDD": "+3V3", "GND": "GND", "SDA": "SDA"}, (W - 1.85, 6.25, 270), "C504893", "I2C address 0x10")
C("100n", "+3V3", ("U8", "2"))

# ---- white power light and a red one beside the USB port ------------------------------------------------------------------------
# On when the pin is high, dark until the firmware fades them in. Turned, to lie side by side between the screw and the socket: close enough to share a window.
# ---- three RGB lights that shine out of the front, on the right for somebody in front of the device (small x) ---------------------------
# The display stands before the front edge, 38 mm wide and level with the left side (x = 22.5 to 60.5); all three are beside it, and clear of the antenna's cut-out.
# Plain RGB, not addressable: those flicker at 1 kHz, which reaches the line-in through the 5 V supply. The S31 dims these far above hearing (all lights: 12 of its 16 LEDC channels).
# On when the pin is LOW: the common pin is at 3.3 V. Lens towards the edge; three small resistors behind each.
def rgb(ref, nets, use, x, y, turn, behind=None, gap=1.56):
    """nets: start of their names. turn 0: shines out of the front, 180: out of the back. behind: x of the resistors, if not behind the light. gap: from its middle to theirs."""
    s = -1 if turn else 1
    ic(ref, "P4-1204RGBWS2", ["G", "B", "R", "+"], "aria:RGB_SIDE", {
        "G": f"{nets}_GK", "B": f"{nets}_BK", "R": f"{nets}_RK", "+": "+3V3"}, (x, y, turn), "C2827295", f"{use}. TUOZHAN P4-1204RGBWS2-1.5T-A")
    for k, colour in enumerate("RGB"):                               # in the order of the pads
        _n["R"] += 1
        two("R", f"R{_n['R']}", "470", FP_R4, f"{nets}_{colour}K", f"{nets}_{colour}", ((behind or x) + s * (-1.35 + 0.95 * k), y + s * gap, 270 - turn), "C25117", "0402")


for i, use in enumerate(("Microphone", "Source", "Network")):       # from left to right for that person
    rgb(f"D{25 + i}", f"LIGHT{i + 1}", use, 4.75 + 6.55 * (2 - i), 1.5, 0)

# ---- microphone, for tuning the equalizer to the room later: behind the display's wires, hears through a hole in the board from below ------------
ic("U9", "SPH0641LM4H-1", "Sensor_Audio:SPH0641LU4H-1", "Sensor_Audio:Knowles_LGA-5_3.5x2.65mm", {
    "DATA": "MIC_DATA", "CLOCK": "MIC_CLK", "SEL": "GND", "GND": "GND", "VDD": "+3V3"}, (48.7, 6.6, 0), "C497724", "Do not wash the board or blow into the hole")
C("100n", "+3V3", ("U9", "5"))
R("33", "MIC_CLK_MCU", "MIC_CLK", ("U1", "19"))

# ---- knob: four holes for wires to an EC11 encoder with push switch, held by its nut in the case; optional ---------------------------------
# The contacts close to ground; 10 k and 10 nF take the worst of their bounce, the pulse counter filters the rest.
ic("J9", "KNOB", ["GND", "A", "B", "PUSH"], "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical", {
    "GND": "GND", "A": "KNOB_A", "B": "KNOB_B", "PUSH": "KNOB_PUSH"}, (30.6, 1.9, 90), note="Holes for wires, 3.3 V signals. The encoder's middle pin and the switch's other pin go to GND")
for i, net in enumerate(("KNOB_A", "KNOB_B", "KNOB_PUSH")):
    two("R", f"R{48 + i}", "10k", FP_R4, "+3V3", net, (29.55 + 1.9 * i, 5.75, 270), "C25744", "0402")
    two("C", f"C{35 + i}", "10n", "Capacitor_SMD:C_0402_1005Metric", net, "GND", (30.5 + 1.9 * i, 5.75, 90), "C15195", "0402")
_n["R"] += 3; _n["C"] += 3

# One light on the back, the same kind as in the front. From left to right, seen from behind: power, USB-C, line-in, line-out.
# It is exactly behind the outermost light of the front. It is white, or red when something is wrong, or whatever the firmware likes. Its resistors are beside it: behind it is a screw.
rgb("D24", "LIGHT4", "Power", 4.75, H - 1.5, 180, behind=7.0, gap=1.65)
# Two more beside the audio sockets (D28, D29, R54 to R59) went on 2026-12-25: the display and the source light say the same. The other parts keep their numbers.
_n["R"] += 6

# ---- against ringing when a cable is plugged into a live USB-A port ---------------------------------------------------------------
# The cable's coil and C1 swing up to 7.8 V with a thick cable; the converter stands 6. These four keep it near 5.1 V (sim/power.py). All basic parts.
# At the end of this list: a new part further up would renumber all others.
R("1", "+5V", "DAMP1", (23.0, H - 7.9, 270))
R("1", "+5V", "DAMP2", (24.9, H - 8.7, 270))
C("22u", "DAMP1", (22.0, H - 5.35, 180), note="With 1 ohm in series: damps the 5 V input")
C("22u", "DAMP2", (20.6, H - 2.55, 270), note="With 1 ohm in series: damps the 5 V input. Between the USB socket and the case's guide for the optical plug, out of the way of both")

# ---- static discharge into the audio sockets, radio noise on the USB cable (sim/esd.py, sim/emc.py) ---------------------------------------
# One diode at each contact that a finger or a charged plug can touch: 5 V both ways, far above the 3 V of the music, and only 1.5 pF. Without them
# a spark of 4 kV puts three times as much into the DAC and into the S31 as their factory tests do.
TVS = ("H5VSD3B", "Diode_SMD:D_SOD-323")
for ref, net, at in (("D30", "IN_L", (45.5, H - 17.0, 180)), ("D31", "IN_R", (31.95, H - 8.0, 270)), ("D32", "OUT_L", (60.0, H - 6.5, 90)), ("D33", "OUT_R", (48.25, H - 17.75, 90))):
    two("TVS", ref, *TVS, net, "GND", at, "C20615806", "Static discharge. Works both ways. A preferred part at JLCPCB: no fee")
C("100n", "VBUS", (8.75, H - 8.75, 90), note="Keeps the converter's pulses out of the USB cable")

# ---- optical output (TOSLINK), an experiment: an ordinary red 3 mm LED, lying flat, shines into the cable, which the case holds ----------------------
# I2S0 only receives the microphone; its sending half is free and has a clock of its own, so it can send S/PDIF at 6.1 Mbit/s for 48 kHz. That is the firmware's part, not written yet.
# The cable's middle is 3.1 mm above the board (JEITA RC-5720C: the plug is 6 mm square), too high for the small lights. Soldered by hand, so that others can be tried: clear, bright, 650 nm.
# About 12 mA while the pin is LOW. The resistor is at the module: the line behind it swings by 1.5 V instead of 3.3.
OPTICAL_X = 27.25                          # the middle of the cable: 3.2 mm of wall on both sides, to USB-C and to line-in
two("LED", "D34", "LED 3 mm red", "aria:LED_FLAT_3MM", "OPTICAL_K", "+3V3", (OPTICAL_X - 1.27, H - 14.1, 0), "", "Optical output. Legs bent by 90 degrees, middle 3.1 mm above the board. The square pad is the short leg")
R("100", "OPTICAL", "OPTICAL_K", (20.8, 30.6, 270))

# ---- test pads on the underside: bare copper, 1.5 mm, for a probe or a thin wire ------------------------------------------------
# label, net, position (seen from the top)
TEST = [("VBUS", "VBUS", 11.0, 46.6), ("D-", "USB_N", 15.0, 46.6), ("D+", "USB_P", 19.0, 46.6), ("GND", "GND", 23.0, 46.6),      # USB, near its lines
        ("5V", "+5V", 25.8, 46.6), ("3V3", "+3V3", 29.8, 46.6),                                                                # 4 mm apart: room for readable labels
        ("EN", "EN", 23.0, 50.4), ("BOOT", "BOOT", 27.0, 50.4), ("J-", "JTAG_N", 31.0, 50.4), ("J+", "JTAG_P", 35.0, 50.4),     # J: USB serial/JTAG, the second way in
        ("MCLK", "MCLK", 30.0, 9.5), ("BCK", "BCK", 34.0, 9.5), ("LRCK", "LRCK", 38.0, 9.5), ("DAC", "DAC_DIN", 42.0, 9.5),  # audio
        ("ADC", "ADC_OUT", 46.0, 9.5), ("GND", "GND", 50.0, 9.5), ("5VA", "+5VA", 54.0, 9.5), ("3V3A", "+3V3A", 58.0, 9.5)]
for i, (label, net, x, y) in enumerate(TEST):
    PARTS[f"TP{i + 1}"] = dict(kind="TP", value=label, fp="aria:TEST_PAD", nets={"1": net}, at=(x, y, 0), lcsc="", note="Bare pad")

# ---- the placement the owner agreed to on 2026-12-24 -------------------------------------------------------------------------
# Where the placer had put the small parts that only name a neighbour (x, y, rotation). Fixed since then, or any change would shuffle them again.
# Moved for the touch lines and for a ground via at the USB protection: R1, R30 and R32 to R34.
# Take a part out of this list to let the placer look for a new spot.
AGREED = {
    "R1": (10.35, 47.35, 90), "R2": (17.75, 48, 0), "R3": (12, 47.25, 90), "R4": (17.75, 45.5, 90), "R7": (11.25, 6.75, 90), 
    "C1": (13, 39.75, 180), "C2": (14, 37, 90), "C3": (26.25, 39, 270), "R9": (18.25, 41.25, 180), "R10": (18.5, 43, 0), "FB1": (53.85, 10.75, 0),
    "C6": (9.25, 33.5, 270), "C7": (8.5, 29, 180), "R11": (10, 36.25, 0), "C8": (9.5, 30.75, 180),
    "R12": (28.5, 10.5, 180), "R13": (28.5, 16, 0), "R14": (28.5, 14.25, 0), "R15": (28.5, 12.5, 0), "R16": (31.75, 12, 0), "C18": (59.5, 43, 90),
    "C19": (49, 40.75, 0), "R19": (51.5, 10.75, 90), "C21": (43.25, 19.75, 270), "R20": (55.5, 13.25, 270), "C22": (41, 19.75, 270), "C23": (42.5, 11.25, 180),
    "C27": (45.25, 12, 90), "C28": (34.75, 16.5, 0), "C29": (32, 15.75, 90), "R22": (35, 12, 0), "R23": (42.75, 40, 90), "R24": (45.25, 40.75, 180),
    "C30": (37.75, 19.75, 90), "C31": (35.75, 19.75, 90), "R25": (37, 22.5, 180), "R26": (36.5, 40, 90), "R27": (39.5, 38.6, 0), "R28": (40.25, 40.5, 180),
    "R29": (53.75, 40.75, 180), "C32": (44.5, 36.25, 0), "R31": (20.5, 34, 0), "R32": (32.9, 28, 0), "R33": (35.5, 25.9, 0), "R34": (28.5, 27, 0),
    "R35": (29.75, 33.6, 270), "R47": (38.25, 11.5, 0), "C33": (56.2, 8.6, 180), "C34": (46.1, 6.5, 90), "C4": (56.9, 10.85, 180), "C5": (59.9, 10.85, 0),
}
for _ref, _at in AGREED.items(): PARTS[_ref]["at"] = _at

# ---- board ------------------------------------------------------------------------------------------------------------
HOLES = [(25.25, 3.7), (W - 7.2, 3.7), (4.0, H - 6.9), (W - 4.0, H - 18.5)]     # M3; the last one in front of the jacks, whose nuts hold the corner
SCREW_HEAD = 6.0
# Cut-out for the antenna, as on esp_click but with 3 mm of air on both sides; x, y, x, y
NOTCH_RADIUS = 1.5                         # of all corners of the cut-outs
NOTCHES = [(0, 6.3, 6.5, 30.4)]               # the arm in front of it carries the outermost light
CORNER_ARM = 2.5                           # radius of that arm's corner, so that the light has a straight edge
KEEP_FLAT = (28.8, 4.6, 46.0, 9.0)       # no parts here: the name
NOTCH_CLEAR = 4.0                          # neither copper nor parts on the rear arm within this distance of the cut-out
NOTCH_CLEAR_FRONT = 1.7                    # the same on the front arm: only the outermost light, its resistors and their short lines, no ground

SPRING_PAD = 5.5           # bare pad under a spring; larger ones come nearer than 0.6 mm to other lines
SPRING_CLEAR = 3.5         # no copper areas within this radius of a spring
SPRING_TRACKS = 3.2        # no tracks but its own within this radius
SPRING_ROOM = 3.4          # no parts within this radius

# ---- drawn by generate.py, not by the router ----------------------------------------------------------------------------
# USB: 480 Mbit/s want a pair of 90 ohm. 0.25 mm wide with 0.15 mm between them make about 81 over JLCPCB's 0.21 mm of 7628 (er 4.4), with ground 0.2 mm beside them.
# From the socket through the protection chip and the resistors on the top, then below the power converter to the module on the bottom, up again to pads 54 and 55.
# (between the module's pads at the edge is no room on the top). N is on the left all the way, as at the module.
PAIR_WIDTH, PAIR_GAP = 0.25, 0.15
_y = H - 64                                 # the back part moves with the back edge
PAIR = [                                    # net, layer, points
    ("USB_N", "F", [(14.4, 57.9 + _y), (14.4, 57.2 + _y), (13.65, 57.2 + _y)]),                                         # joins A7 and B7 before the socket's pads,
    ("USB_P", "F", [(13.9, 58.2 + _y), (13.9, 58.9 + _y), (14.9, 58.9 + _y), (14.9, 58.2 + _y)]),                    # A6 and B6 behind them: no via needed
    ("USB_N", "F", [(13.4, 57.9 + _y), (13.4, 57.45 + _y), (13.65, 57.2 + _y), (13.65, 56.65 + _y), (14.5, 55.8 + _y), (14.5, 55.2 + _y), (14.1, 54.8 + _y), (14.1, 54.45 + _y), (14.4, 54.45 + _y), (14.65, 54.2 + _y),
                    (14.65, 52.0 + _y), (14.2, 51.55 + _y), (14.0, 51.105 + _y)]),
    ("USB_P", "F", [(14.9, 57.9 + _y), (14.9, 57.4 + _y), (15.2, 57.1 + _y), (15.2, 56.65 + _y), (16.05, 55.8 + _y), (16.05, 55.25 + _y), (15.6, 54.8 + _y), (15.6, 54.45 + _y), (15.3, 54.45 + _y), (15.05, 54.2 + _y),
                    (15.05, 52.0 + _y), (15.5, 51.55 + _y), (15.7, 51.105 + _y)]),
    ("USB_DM", "F", [(14.0, 49.455 + _y), (14.95, 48.505 + _y), (14.95, 48.35 + _y)]),
    ("USB_DP", "F", [(15.7, 49.455 + _y), (15.75, 49.0 + _y), (15.75, 48.35 + _y)]),
    ("USB_DM", "F", [(17.2, 24.2), (17.2, 22.45)]), ("USB_DP", "F", [(18.0, 24.2), (18.0, 22.45)])]
PAIR_MIDDLE = [(15.35, 40.05), (15.35, 39.9), (20.0, 35.25), (20.0, 28.6), (17.6, 26.2), (17.6, 24.5)]      # on the bottom: both lines beside this one, half way between two springs
PAIR_VIAS = [("USB_DM", 14.95, 40.35), ("USB_DP", 15.75, 40.35), ("USB_DM", 17.2, 24.2), ("USB_DP", 18.0, 24.2),
             ("GND", 13.0, 41.1), ("GND", 16.52, 40.5), ("GND", 16.4, 24.2), ("GND", 18.8, 24.2),               # the way back changes the layer beside each of them
             ("USB_N", 14.5, 47.2), ("USB_P", 16.05, 47.2)]                                                   # to the test pads
PAIR_TEST = [("USB_N", "B", [(14.5, 47.2), (15.0, 46.6)]), ("USB_P", "B", [(16.05, 47.2), (18.4, 46.75), (19.0, 46.6)])]
# Two lines that the router leads in wide detours: the converter's feedback, and the left input (layer F: top, B: bottom) with its vias
DRAWN = [
    ("FB", "F", [(15.86, 39.55), (16.33, 39.55), (16.86, 40.08), (16.96, 40.08), (17.43, 40.55), (17.43, 42.75), (17.68, 43.0)]),
    ("DIV_L", "F", [(42.75, 39.17), (42.75, 32.33), (38.23, 27.81), (38.23, 23.6)]), ("DIV_L", "B", [(38.23, 23.6), (38.23, 22.95), (33.8, 18.52)]), ("DIV_L", "F", [(33.8, 18.52), (33.8, 16.5)]),
]
DRAWN_VIAS = [("DIV_L", 38.23, 23.6), ("DIV_L", 33.8, 18.52)]
# Heat: twelve vias in the gaps between the nine ground pads under the module, never in a pad.
HEAT = [(x, y) for x in (14.21, 15.61, 17.01) for y in (19.15, 20.55)] + [(x, y) for x in (14.91, 16.31) for y in (18.45, 19.85, 21.25)]

# Touch: the lines from the module to their resistors. All six leave it side by side; the router either crowds them or finds no way.
# 0.8 mm from line to line, so 0.6 between them. T1 and T2 go down on the left of the USB pair, the others above the heat vias to the right.
# Net, pad, on the top to a via, on the bottom to the next via, on the top to the resistor.
TOUCH_LINES = [
    ("TOUCH1_MCU", (13.0, 20.25), [(11.2, 20.25), (11.2, 25.9), (12.9, 27.6), (16.45, 27.6), (17.7, 28.85)], (18.75, 29.375)),
    ("TOUCH2_MCU", (13.0, 21.05), [(12.0, 21.05), (12.0, 25.6), (13.2, 26.8), (16.73, 26.8), (18.9, 28.97), (18.9, 34.4)], (19.675, 34.0)),
    ("TOUCH3_MCU", (13.0, 17.05), [(12.0, 17.05), (25.2, 17.05), (26.0, 17.85), (26.0, 26.03), (27.07, 27.1), (31.0, 27.1), (31.1, 27.2)], (32.075, 28.0)),
    ("TOUCH4_MCU", (13.0, 18.65), [(11.2, 18.65), (11.2, 17.05), (12.0, 16.25), (26.0, 16.25), (26.8, 17.05), (26.8, 25.7), (27.4, 26.3), (33.3, 26.3)], (34.675, 25.9)),
    ("TOUCH5_MCU", (13.0, 19.45), [(10.4, 19.45), (10.4, 16.25), (11.2, 15.45), (26.8, 15.45), (27.6, 16.25), (27.6, 25.5)], (27.675, 27.0)),
    ("TOUCH6_MCU", (13.0, 17.85), [(12.0, 17.85), (24.4, 17.85), (25.2, 18.65), (25.2, 26.36), (29.75, 30.91), (29.75, 31.5)], (29.75, 32.775))]
# Lights on pads under the module: straight out from under it to a via each, the router does the rest.
LIGHT_LINES = [("LIGHT3_R", (14.0, 17.25), (14.0, 13.8)), ("LIGHT3_G", (14.8, 17.25), (14.8, 13.8)), ("LIGHT2_R", (15.6, 17.25), (15.6, 13.8)), ("LIGHT2_B", (16.4, 17.25), (16.4, 13.8))]
# A ground via of its own for the USB protection chip: what it catches must not have to look for a way.
# The same for the diodes at the audio sockets and the capacitor at the USB socket.
GUARD = [("GND", (12.65, 53.3 + _y), (13.71, 53.5 + _y)), ("GND", (44.45, 46.0 + _y), (44.45, 47.0 + _y)),
         ("GND", (60.95, 56.45 + _y), (60.0, 56.45 + _y)), ("GND", (48.25, 44.2 + _y), (48.25, 45.2 + _y)), ("GND", (32.95, 56.45 + _y), (31.95, 57.05 + _y)), ("GND", (8.75, 53.4 + _y), (8.75, 54.45 + _y))]

# The damping of the 5 V input: short and wide from the fuse, and two ground vias for each capacitor.
DAMP_LINES = [("+5V", [(23.4, 49.39 + _y), (24.65, 50.64 + _y), (24.65, 54.3 + _y), (23.8, 55.15 + _y), (23.0, 55.28 + _y)]), ("DAMP1", [(23.0, 56.92 + _y), (22.95, 58.65 + _y)]), ("DAMP2", [(24.9, 56.12 + _y), (24.3, 56.9 + _y), (24.3, 59.9 + _y), (23.7, 60.5 + _y), (20.6, 60.5 + _y)]),
              ("GND", [(21.05, 58.65 + _y), (21.05, 57.2 + _y)]), ("GND", [(21.05, 58.65 + _y), (19.85, 58.65 + _y)]), ("GND", [(20.6, 62.4 + _y), (21.95, 62.0 + _y)]), ("GND", [(20.6, 62.4 + _y), (21.95, 63.05 + _y)])]

# Track widths; everything else 0.2. GND and +3V3 have a layer of their own.
WIDTHS = {"+5V_ADC": 0.3, "GND": 0.3, "+3V3": 0.4, "+5V": 0.6, "VBUS": 0.6, "DEBUG_5V": 0.6, "SW": 0.6, "DAMP1": 0.6, "DAMP2": 0.6, "+5VA": 0.3, "+3V3A": 0.3}

# More distance to other nets than the usual 0.15 for touch lines and analog audio.
QUIET = {n: 0.3 for n in ("IN_L", "IN_R", "DIV_L", "DIV_R", "OUT_L", "OUT_R")}
QUIET.update({f"TOUCH{i + 1}": 0.6 for i in range(TOUCHES)})  # they reach across the board, past fast lines

# ---- factory assembly: JLCPCB's Economic service, 2026-12-23 ---------------------------------------------------------
# It does not take the module; jacks, springs and display are quick by hand. Every type of part that is not
# "basic" or "preferred" costs about $3 per order. The fuse is one of them, but buying it elsewhere costs more (2026-12-25).
FACTORY_SKIP = {"J8", "J9", "DS1", "D34", "SW3", "SW4", "SW5", "SW6", "SW7", "SW8"}
FACTORY_SKIP |= {f"TP{i + 1}" for i in range(len(TEST))}
# Other part numbers than on the board, such as {"U4": ("PCM5100APWR", "C131154")}: fits as well, but with more noise (100 instead of 112 dB).
# In the files, but unticked in the order and soldered by hand as things are on 2026-12-25: the module (none there, and it needs the Standard service),
# the DAC (sold out) and the jacks (bought already). Later orders can leave them ticked.
FACTORY_UNTICK = {"U1", "U4", "J6", "J7"}
FACTORY_PART = {ref: ("Button TS-1187A-B-A-B", "C318884") for ref in ("SW1", "SW2")}       # one line in the list
FACTORY_PART |= {"U1": ("ESP32-S31-WROOM-1-N16R16V", "C55371224")}
FACTORY_PART |= {ref: ("Jack PJ-324M0", "C2884986") for ref in ("J6", "J7")}              # XKB: pins as on our PJ-324M, compared with JLCPCB's drawing
# What JLCPCB's drawings are turned by, compared with KiCad's (their preview shows whether it is right)
FACTORY_TURN = {"SOT-23": 180, "TSSOP-": 270, "PJ-324M": 270}
# Where their middle of a part lies, seen from KiCad's, before turning (mm): for them it is the middle of the pads. USB-C: compared by the
# holes of its legs. Light sensor: by its body, so that its four contacts lie within our pads.
FACTORY_SHIFT = {"USB_C_Receptacle_XKB_U262": (0, -1.386), "VEML7700_SIDE": (0, 0.5), "PJ-324M": (0.325, 7.325),
                 "ESP32-S31-WROOM-1": (0, 1.12)}      # the module: JLCPCB has no drawing of it yet, so check its place and direction in their preview
