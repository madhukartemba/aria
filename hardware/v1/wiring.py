#!/usr/bin/env python3
"""Checks the wiring of the finished board file against the datasheets: pinouts, levels, pins that must not be used. Fails on a mistake."""
import sys
import pcbnew
import design as D

b = pcbnew.LoadBoard("aria-v1.kicad_pcb")
pin = {(f.GetReference(), p.GetNumber()): p.GetNetname().lstrip("/") for f in b.GetFootprints() for p in f.Pads() if p.GetNumber()}
on = {}
for k, net in pin.items():
    on.setdefault(net, set()).add(k)
value = lambda r: D.PARTS[r]["value"]
bad, done = [], 0


def check(ok, what):
    global done
    done += 1
    if not ok:
        bad.append(what)


def pins(ref, *nets):
    for i, net in enumerate(nets):
        if net is not None:
            check(pin[ref, str(i + 1)] == net, f"{ref}.{i + 1} is {pin[ref, str(i + 1)]}, should be {net}")


def between(net1, net2, val, prefix):
    """A part of this value between two nets."""
    return any({pin[r, "1"], pin[r, "2"]} == {net1, net2} for r in D.PARTS if r.rstrip("0123456789") == prefix and value(r) == val)


def farads(net):
    unit = {"p": 1e-6, "n": 1e-3, "u": 1.0}
    return sum(float(v.replace("2u2", "2.2u").replace("2n2", "2.2n")[:-1]) * unit[v[-1] if v[-1] in "pnu" else v.replace("2u2", "2.2u")[-1]]
               for r, n in on[net] if r[0] == "C" and r[1:].isdigit() for v in [value(r).replace("2u2", "2.2u").replace("2n2", "2.2n")])


G = "GND"
# ---- audio: pin tables of TI's datasheets PCM510xA and PCM1808
pins("U4", "+3V3A", "CAPP", G, "CAPM", "VNEG", "DAC_L", "DAC_R", "+3V3A", G, G, G, G, "BCK", "DAC_DIN", "LRCK", G, "XSMT", "LDOO", G, "+3V3A")
pins("U3", "VREF", G, "+5V_ADC", "+3V3", G, "MCLK", "LRCK", "BCK", "ADC_DOUT", G, G, G, "VIN_L", "VIN_R")
check(between("CAPP", "CAPM", "2u2", "C") and between("VNEG", G, "2u2", "C") and between("LDOO", G, "1u", "C"), "DAC capacitors")
for side in "LR":
    check(between(f"DAC_{side}", f"OUT_{side}", "470", "R") and between(f"OUT_{side}", G, "2n2", "C"), f"output filter {side}")
    check(between(f"IN_{side}", f"DIV_{side}", "10k", "R") and between(f"DIV_{side}", G, "12k", "R") and between(f"DIV_{side}", f"VIN_{side}", "10u", "C"), f"input divider {side}")
for j, l, r in (("J6", "OUT_L", "OUT_R"), ("J7", "IN_L", "IN_R")):
    check(pin[j, "1"] == G and pin[j, "5"] == l and pin[j, "2"] == r, f"{j}: tip is left, ring is right")
check(between("+5VA", "+5V_ADC", "10", "R") and farads("+5V_ADC") > 50, "filter of the ADC's 5 V")
check(on["+3V3A"].isdisjoint({("U1", "2"), ("U2", "2")}), "a radio on the DAC's supply")
for net in ("BCK", "LRCK", "MCLK"):
    check(between(net + "_S3", net, "33", "R"), f"33 ohm in {net}")
check(between("DIN_S3", "DAC_DIN", "33", "R"), "33 ohm in DAC_DIN")
check(between("XSMT", G, "47k", "R"), "XSMT needs its pull-down: silent while starting")

# ---- power
pins("U5", "+5V", G, "SW", "+5V", "FB")
pins("U7", "+5VA", G, "+5VA", None, "+3V3A")
check(between("+3V3", "FB", "100k", "R") and between("FB", G, "22k", "R"), "3.33 V divider")
check(farads("+3V3") + farads("+3V3_BT") <= 47 * 1.0 + 1.5, f"{farads('+3V3') + farads('+3V3_BT'):.1f} uF on 3.3 V, TLV62569 allows 47")
print(f"  3.3 V: {farads('+3V3') + farads('+3V3_BT'):.1f} uF; 5 V: {farads('+5V') + farads('+5VA'):.1f} uF; ADC 5 V: {farads('+5V_ADC'):.1f} uF")
check(between("VBUS", "+5V", "2 A polyfuse", "F"), "fuse")
pins("J8", G, "S3_TX", "S3_RX", "DEBUG_5V")
check(on["DEBUG_5V"] == {("J8", "4"), ("D1", "2")} and pin["D1", "1"] == "VBUS", "the debug connector's 5 V goes through D1 only, cathode to VBUS")

# ---- USB-C
for p, net in dict(A4="VBUS", A9="VBUS", B4="VBUS", B9="VBUS", A1=G, A12=G, B1=G, B12=G, A5="CC1", B5="CC2", A6="USB_P", B6="USB_P", A7="USB_N", B7="USB_N").items():
    check(pin["J1", p] == net, f"USB-C {p}")
check(between("CC1", G, "5k1", "R") and between("CC2", G, "5k1", "R"), "5.1 k on CC1 and CC2, one each")
pins("U6", "USB_N", G, "USB_P", "USB_P", "VBUS", "USB_N")
check(between("USB_N", "USB_DM", "22", "R") and between("USB_P", "USB_DP", "22", "R"), "USB series resistors")

# ---- ESP32-S3-WROOM-1 (module pin -> GPIO as in its datasheet)
S3 = {4: 4, 5: 5, 6: 6, 7: 7, 8: 15, 9: 16, 10: 17, 11: 18, 12: 8, 13: 19, 14: 20, 15: 3, 16: 46, 17: 9, 18: 10, 19: 11, 20: 12, 21: 13, 22: 14, 23: 21, 24: 47,
      25: 48, 26: 45, 27: 0, 28: 35, 29: 36, 30: 37, 31: 38, 32: 39, 33: 40, 34: 41, 35: 42, 36: 44, 37: 43, 38: 2, 39: 1}
s3 = {g: pin["U1", str(p)] for p, g in S3.items()}
free = lambda net: net.startswith("unconnected")
for g in (35, 36, 37): check(free(s3[g]), f"S3 GPIO {g} belongs to the PSRAM")
for g in (45, 46): check(free(s3[g]), f"S3 GPIO {g} is a strapping pin")      # 3 only chooses the JTAG source, and only with an eFuse burnt
for g, net in {0: "S3_BOOT", 1: "TOUCH1_S3", 2: "TOUCH2_S3", 7: "TOUCH3_S3", 8: "TOUCH4_S3", 3: "TOUCH5_S3", 14: "TOUCH6_S3", 4: "BCK_S3", 5: "LRCK_S3", 6: "DIN_S3", 18: "MCLK_S3", 39: "ADC_OUT", 48: "XSMT",
               19: "USB_DM", 20: "USB_DP", 15: "SDA", 16: "SCL", 43: "S3_TX", 44: "S3_RX", 21: "BT_BCK", 38: "BT_WS", 47: "BT_RX_DATA", 13: "BT_TX_DATA",
               9: "BT_UART_TX", 10: "BT_UART_RX", 11: "BT_EN", 12: "BT_BOOT", 40: "KNOB_A", 41: "KNOB_B", 42: "KNOB_PUSH", 17: "POWER_LIGHT"}.items():
    check(s3[g] == net, f"S3 GPIO {g} is {s3[g]}, should be {net}")
check(all(g <= 14 for g, n in s3.items() if n.startswith("TOUCH")), "touch only works on GPIO 1 to 14")
print("  S3, free:", sorted(g for g, n in s3.items() if free(n)))

# ---- ESP32-WROOM-32E
E32 = {4: 36, 5: 39, 6: 34, 7: 35, 8: 32, 9: 33, 10: 25, 11: 26, 12: 27, 13: 14, 14: 12, 16: 13, 23: 15, 24: 2, 25: 0, 26: 4, 27: 16, 28: 17, 29: 5, 30: 18, 31: 19, 33: 21,
       34: 3, 35: 1, 36: 22, 37: 23}
e = {g: pin["U2", str(p)] for p, g in E32.items()}
for g in (5, 12, 15): check(free(e[g]), f"ESP32 GPIO {g} is a strapping pin")
# GPIO 2 must not be high while the ESP32 starts for flashing: a light to ground keeps it low
check(between(e[2], "D26_A", "1k", "R") and pin["D26", "1"] == G, "ESP32 GPIO 2 may only drive a light to ground")
for g, n in e.items():
    if g >= 34 and not free(n): check(n in ("CC1_SENSE", "CC2_SENSE", "5V_SENSE"), f"ESP32 GPIO {g} is input only, without a pull-up")
    if n in ("CC1_SENSE", "CC2_SENSE", "5V_SENSE"): check(g >= 32, f"{n} needs ADC1: ADC2 is shared with the radio")
    if n in ("LINE_DETECT", "OUT_DETECT"): check(g < 34, f"{n} needs a pin with a pull-up")
for g, net in {0: "BT_BOOT", 1: "BT_UART_RX", 3: "BT_UART_TX", 26: "BT_BCK", 25: "BT_WS", 23: "BT_RX_DATA", 22: "BT_TX_DATA", 14: "MIC_CLK_BT", 13: "MIC_DATA"}.items():
    check(e[g] == net, f"ESP32 GPIO {g} is {e[g]}, should be {net}")
print("  ESP32, free:", sorted(g for g, n in e.items() if free(n)))
for net in ("S3_EN", "BT_EN"):
    check(any(value(r) == "10k" for r, _ in on[net] if r[0] == "R") and any(value(r) == "1u" for r, _ in on[net] if r[0] == "C"), f"{net}: 10 k and 1 uF")
# Levels, with the pull-up's 45 k and a pessimistic 30 k; low is below 0.25 x 3.3 V
for name, r in (("line-in", 1.0 + 1 / (1 / 10 + 1 / 22)), ("line-out", 4.7 + 0.47)):
    low = [3.3 * r / (r + up) for up in (45, 30)]
    check(low[1] < 0.825, f"{name}: no plug reads {low[1]:.2f} V")
    print(f"  {name} without a plug: {low[0]:.2f} V, at worst {low[1]:.2f} V (limit 0.83 V)")

check(between("OUT_SWITCH", "OUT_DETECT", "4k7", "R") and between("OUT_DETECT", G, "2u2", "C"), "line-out detection needs its filter: the music would pull the pin below 0 V")
# ---- directions: every signal has exactly one sender, and each pin can do its part (ESP32 GPIO 34 to 39 are inputs only)
# net: (sender, receivers); "S3 9" is GPIO 9 of the S3, "BT 3" GPIO 3 of the ESP32, others are part.pin
SIGNALS = {
    "BCK_S3": ("S3 4", "U4.13 U3.8"), "LRCK_S3": ("S3 5", "U4.15 U3.7"), "DIN_S3": ("S3 6", "U4.14"), "MCLK_S3": ("S3 18", "U3.6"),
    "ADC_OUT": ("U3.9", "S3 39"), "XSMT": ("S3 48", "U4.17"),
    "BT_BCK": ("BT 26", "S3 21"), "BT_WS": ("BT 25", "S3 38"), "BT_RX_DATA": ("BT 23", "S3 47"), "BT_TX_DATA": ("S3 13", "BT 22"),
    "BT_UART_TX": ("S3 9", "BT 3"), "BT_UART_RX": ("BT 1", "S3 10"), "MIC_CLK_BT": ("BT 14", "U9.4"), "MIC_DATA": ("U9.1", "BT 13"),
    "LIGHT_IN": ("BT 4", ""), "LIGHT_OUT": ("BT 21", ""), "POWER_LIGHT": ("S3 17", ""), "KNOB_A": ("J9.2", "S3 40"), "KNOB_B": ("J9.3", "S3 41"), "KNOB_PUSH": ("J9.4", "S3 42"), "INDICATOR1": ("BT 27", ""), "INDICATOR2": ("BT 2", ""), "INDICATOR3": ("BT 16", ""), "INDICATOR4": ("BT 17", ""), "INDICATOR5": ("BT 18", ""), "INDICATOR6": ("BT 19", ""),
    "LINE_DETECT": ("J7.4", "BT 33"), "OUT_DETECT": ("J6.4", "BT 32"), "CC1_SENSE": ("J1.A5", "BT 36"), "CC2_SENSE": ("J1.B5", "BT 39"), "5V_SENSE": ("", "BT 34")}
RX0, TX0 = "BT 3", "BT 1"                          # the ESP32's boot loader listens on 3 and answers on 1, for flashing by the S3


def net_of(end):
    if end.startswith("S3 "): return s3[int(end[3:])]
    if end.startswith("BT "): return e[int(end[3:])]
    return pin[tuple(end.split("."))]


def reaches(end, net):
    """Directly or through one series resistor."""
    n = net_of(end)
    return n == net or any({pin[r, "1"], pin[r, "2"]} == {n, net} for r in D.PARTS if r[0] == "R" and r[1:].isdigit())


for net, (sender, receivers) in SIGNALS.items():
    if sender:
        check(reaches(sender, net), f"{net}: {sender} does not send it")
        check(not (sender.startswith("BT ") and int(sender[3:]) >= 34), f"{net}: ESP32 GPIO {sender[3:]} cannot send")
    for x in [receivers] if receivers.startswith(("S3 ", "BT ")) else receivers.split():
        check(reaches(x, net), f"{net}: {x} does not receive it")
    chips = {f"{u} {g}" for u, m in (("S3", s3), ("BT", e)) for g, n in m.items() if n == net}
    check(chips <= {sender, receivers}, f"{net}: another pin is on it: {chips}")
check(SIGNALS["BT_UART_TX"][1] == RX0 and SIGNALS["BT_UART_RX"][0] == TX0, "S3 sends to the ESP32's RX and hears its TX")
# Everything on the two chips is either in the table above or of a kind that needs no direction
other = {"S3_BOOT", "SDA", "SCL", "USB_DM", "USB_DP", "S3_TX", "S3_RX", "BT_EN", "BT_BOOT"} | {f"TOUCH{i + 1}_S3" for i in range(D.TOUCHES)}
for name, m in (("S3", s3), ("ESP32", e)):
    for g, n in m.items(): check(free(n) or n in SIGNALS or n in other, f"{name} GPIO {g}: {n} has no direction")

# ---- I2C, microphone, white lights, test pads
pins("DS1", G, "+3V3", "SCL", "SDA"); pins("U8", "SCL", "+3V3", G, "SDA"); pins("U9", "MIC_DATA", G, G, "MIC_CLK", "+3V3")
for r in ("D21", "D22", "D24", "D25", "D26", "D27", "D28", "D29", "D30"): check(pin[r, "1"] == G, f"{r}: cathode to ground")
for r in ("D21", "D22", "D24", "D25", "D26", "D27", "D28", "D29", "D30"):
    check(any(value(q) == "1k" for q, _ in on[pin[r, "2"]] if q[0] == "R"), f"{r} needs its own resistor")
check(pin["J9", "1"] == G, "knob: pin 1 to ground")
for net in ("KNOB_A", "KNOB_B", "KNOB_PUSH"):
    check(between("+3V3", net, "10k", "R") and between(net, G, "10n", "C"), f"{net}: 10 k to 3.3 V and 10 nF to ground")
# Every net has at least two ends, every small part two different ones
for net, ends in on.items():
    if not free(net) and net: check(len({r for r, _ in ends if not r.startswith("TP")}) >= 2, f"{net} leads nowhere")
for r, p in D.PARTS.items():
    if set(p.get("nets") or ()) == {"1", "2"}: check(pin[r, "1"] != pin[r, "2"], f"{r} is shorted")

print("\n".join("BAD: " + x for x in bad) or f"wiring: {done} checks ok")
sys.exit(bool(bad))
