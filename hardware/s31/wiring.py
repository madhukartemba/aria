#!/usr/bin/env python3
"""Checks the wiring of the finished board file against the datasheets: pinouts, levels, pins that must not be used. Fails on a mistake."""
import sys
import pcbnew
import design as D

b = pcbnew.LoadBoard("aria-s31.kicad_pcb")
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
    check(between(f"IN_{side}", f"DIV_{side}", "10k", "R") and between(f"DIV_{side}", G, "10k", "R") and between(f"DIV_{side}", f"VIN_{side}", "10u", "C"), f"input divider {side}")
for j, l, r in (("J6", "OUT_L", "OUT_R"), ("J7", "IN_L", "IN_R")):
    check(pin[j, "1"] == G and pin[j, "5"] == l and pin[j, "2"] == r, f"{j}: tip is left, ring is right")
check(between("+5VA", "+5V_ADC", "10", "R") and farads("+5V_ADC") > 50, "filter of the ADC's 5 V")
check(on["+3V3A"].isdisjoint({("U1", "2")}), "a radio on the DAC's supply")
for net in ("BCK", "LRCK", "MCLK"):
    check(between(net + "_MCU", net, "33", "R"), f"33 ohm in {net}")
check(between("DIN_MCU", "DAC_DIN", "33", "R"), "33 ohm in DAC_DIN")
check(between("XSMT", G, "47k", "R"), "XSMT needs its pull-down: silent while starting")

# ---- power
pins("U5", "+5V", G, "SW", "+5V", "FB")
pins("U7", "+5VA", G, "+5VA", None, "+3V3A")
check(between("+3V3", "FB", "100k", "R") and between("FB", G, "22k", "R"), "3.33 V divider")
check(farads("+3V3") <= 47 * 1.0 + 1.5, f"{farads('+3V3'):.1f} uF on 3.3 V, TLV62569 allows 47")
print(f"  3.3 V: {farads('+3V3'):.1f} uF; 5 V: {farads('+5V') + farads('+5VA'):.1f} uF; ADC 5 V: {farads('+5V_ADC'):.1f} uF")
check(between("VBUS", "+5V", "2 A polyfuse", "F"), "fuse")
pins("J8", G, "TX", "RX", "DEBUG_5V")
check(on["DEBUG_5V"] == {("J8", "4"), ("D1", "2")} and pin["D1", "1"] == "VBUS", "the debug connector's 5 V goes through D1 only, cathode to VBUS")

# ---- USB-C
for p, net in dict(A4="VBUS", A9="VBUS", B4="VBUS", B9="VBUS", A1=G, A12=G, B1=G, B12=G, A5="CC1", B5="CC2", A6="USB_P", B6="USB_P", A7="USB_N", B7="USB_N").items():
    check(pin["J1", p] == net, f"USB-C {p}")
check(between("CC1", G, "5k1", "R") and between("CC2", G, "5k1", "R"), "5.1 k on CC1 and CC2, one each")
pins("U6", None, G, "USB_N", "USB_P", "VBUS", None)
for p in "16": check(pin["U6", p].startswith("unconnected"), f"U6.{p}: only one channel on each USB line, two have too much capacitance")
check(between("USB_N", "USB_DM", "0", "R") and between("USB_P", "USB_DP", "0", "R"), "USB series resistors")

# ---- ESP32-S31-WROOM-1 (module pin -> GPIO: datasheet v0.5, table 3-1, written down here a second time on purpose)
S31 = {4: 2, 5: 3, 6: 4, 7: 5, 8: 0, 9: 1, 10: 6, 11: 7, 12: 35, 13: 33, 14: 34, 15: 20, 16: 21, 17: 22, 18: 23, 19: 24, 20: 25, 21: 36, 22: 37, 23: 38, 24: 39, 25: 40, 26: 60,
       27: 61, 28: 42, 29: 43, 30: 44, 31: 45, 32: 46, 33: 47, 34: 54, 35: 55, 36: 59, 37: 58, 38: 56, 39: 57, 42: 8, 43: 9, 44: 10, 45: 11, 46: 12, 47: 13, 48: 14, 49: 15,
       50: 16, 51: 17, 52: 18, 53: 19, 56: 48, 57: 49, 58: 50, 59: 51, 60: 52, 61: 53}
m = {g: pin["U1", str(p)] for p, g in S31.items()}
free = lambda net: net.startswith("unconnected") or not net
for p, net in {1: G, 2: "+3V3", 3: "EN", 40: G, 41: G, 54: "USB_DM", 55: "USB_DP"}.items(): check(pin["U1", str(p)] == net, f"U1.{p} is {pin['U1', str(p)]}, should be {net}")
check(free(m[36]), "GPIO 36 chooses the flash voltage and is pulled up in the module")
check(free(m[60]), "GPIO 60 must be high for flashing")
check(m[61] == "BOOT" and pin["SW2", "2"] == G, "GPIO 61 low at reset is flashing mode: the BOOT button")
check(m[58] == "TX" and m[59] == "RX", "UART0, for logs and flashing")
check(m[33] == "JTAG_N" and m[34] == "JTAG_P" and {"JTAG_N", "JTAG_P"} <= {pin[r, "1"] for r in D.PARTS if r.startswith("TP")}, "USB serial/JTAG on test pads: the second way in")
check(all(6 <= g <= 19 for g, n in m.items() if n.startswith("TOUCH")) and sum(n.startswith("TOUCH") for n in m.values()) == D.TOUCHES, "touch only works on GPIO 6 to 19")
for g, n in m.items():
    if n.endswith("_SENSE"): check(g in (43, 45, 47, 49), f"{n} needs a positive input of ADC1")
check(between("+5V", "5V_SENSE", "22k", "R") and between("5V_SENSE", G, "10k", "R"), "5 V divider: 5.5 V must stay well below 2 V, where the S31's ADC ends")
print("  S31, free:", sorted(g for g, n in m.items() if free(n)))
check(any(value(r) == "10k" for r, _ in on["EN"] if r[0] == "R") and any(value(r) == "1u" for r, _ in on["EN"] if r[0] == "C"), "EN: 10 k and 1 uF")
check(farads("+3V3") >= 44, "22 uF at the module and 22 uF at the converter")
# Levels, with the pull-up's 45 k and a pessimistic 30 k; low is below 0.25 x 3.3 V
for name, r in (("line-in", 1.0 + 1 / (1 / 10 + 1 / 22)), ("line-out", 4.7 + 0.47)):
    low = [3.3 * r / (r + up) for up in (45, 30)]
    check(low[1] < 0.825, f"{name}: no plug reads {low[1]:.2f} V")
    print(f"  {name} without a plug: {low[0]:.2f} V, at worst {low[1]:.2f} V (limit 0.83 V)")

check(between("OUT_SWITCH", "OUT_DETECT", "4k7", "R") and between("OUT_DETECT", G, "2u2", "C"), "line-out detection needs its filter: the music would pull the pin below 0 V")
# ---- directions: every signal has exactly one sender. net: (sender, receivers); a number is a GPIO of the S31, others are part.pin
SIGNALS = {
    "BCK_MCU": ("37", "U4.13 U3.8"), "LRCK_MCU": ("38", "U4.15 U3.7"), "DIN_MCU": ("39", "U4.14"), "MCLK_MCU": ("40", "U3.6"), "ADC_OUT": ("U3.9", "25"), "XSMT": ("7", "U4.17"),
    "MIC_CLK_MCU": ("24", "U9.4"), "MIC_DATA": ("U9.1", "23"), "LIGHT4_R": ("4", "D24.3"), "LIGHT4_G": ("3", "D24.1"), "LIGHT4_B": ("2", "D24.2"), "IN_LIGHT": ("5", "D28.1 D28.2 D28.3"), "OUT_LIGHT": ("0", "D29.1 D29.2 D29.3"), "KNOB_A": ("J9.2", "22"), "KNOB_B": ("J9.3", "21"), "KNOB_PUSH": ("J9.4", "20"),
    "LIGHT1_R": ("46", "D25.3"), "LIGHT1_G": ("44", "D25.1"), "LIGHT1_B": ("42", "D25.2"), "LIGHT2_R": ("51", "D26.3"), "LIGHT2_G": ("54", "D26.1"), "LIGHT2_B": ("50", "D26.2"),
    "LIGHT3_R": ("53", "D27.3"), "LIGHT3_G": ("52", "D27.1"), "LIGHT3_B": ("55", "D27.2"),
    "LINE_DETECT": ("J7.4", "35"), "OUT_DETECT": ("J6.4", "6"), "CC1_SENSE": ("J1.A5", "43"), "CC2_SENSE": ("J1.B5", "45"), "5V_SENSE": ("", "47")}


def reaches(end, net):
    """Directly or through one series resistor."""
    n = m[int(end)] if end.isdigit() else pin[tuple(end.split("."))]
    return n == net or any({pin[r, "1"], pin[r, "2"]} == {n, net} for r in D.PARTS if r[0] == "R" and r[1:].isdigit())


for net, (sender, receivers) in SIGNALS.items():
    if sender: check(reaches(sender, net), f"{net}: {sender} does not send it")
    for x in receivers.split(): check(reaches(x, net), f"{net}: {x} does not receive it")
    check({str(g) for g, n in m.items() if n == net} <= {sender, receivers}, f"{net}: another pin is on it")
other = {"BOOT", "SDA", "SCL", "TX", "RX", "JTAG_N", "JTAG_P"} | {f"TOUCH{i + 1}_MCU" for i in range(D.TOUCHES)}
for g, n in m.items(): check(free(n) or n in SIGNALS or n in other, f"GPIO {g}: {n} has no direction")

# ---- I2C, microphone, lights, test pads
pins("DS1", G, "+3V3", "SCL", "SDA"); pins("U8", "SCL", "+3V3", G, "SDA"); pins("U9", "MIC_DATA", G, G, "MIC_CLK", "+3V3")
for n, r in enumerate(("D25", "D26", "D27", "D24"), 1):              # datasheet, page 2: 1 green, 2 blue, 3 red are cathodes, 4 is the common anode
    pins(r, f"LIGHT{n}_GK", f"LIGHT{n}_BK", f"LIGHT{n}_RK", "+3V3")
    for c in "RGB": check(between(f"LIGHT{n}_{c}K", f"LIGHT{n}_{c}", "470", "R"), f"{r}: {c} needs its own resistor")
check(sum("LIGHT" in n for n in m.values()) <= 16, "the S31 can dim 16 lights")
for r, n in (("D28", "IN_LIGHT"), ("D29", "OUT_LIGHT")):             # one pin for all three colours: white
    pins(r, f"{n}_GK", f"{n}_BK", f"{n}_RK", "+3V3")
    for c, ohm in ("R", "470"), ("G", "470"), ("B", "2k2"): check(between(f"{n}_{c}K", n, ohm, "R"), f"{r}: {c} needs its own resistor")
for net in ("IN_L", "IN_R", "OUT_L", "OUT_R"): check(between(net, G, "H5VSD3B", "D"), f"{net}: no diode against static discharge")
check(between("VBUS", G, "100n", "C"), "no capacitor at the USB socket")
for n in "12": check(between("+5V", f"DAMP{n}", "1", "R") and between(f"DAMP{n}", G, "22u", "C"), "damping of the 5 V input")
check(pin["J9", "1"] == G, "knob: pin 1 to ground")
for net in ("KNOB_A", "KNOB_B", "KNOB_PUSH"):
    check(between("+3V3", net, "10k", "R") and between(net, G, "10n", "C"), f"{net}: 10 k to 3.3 V and 10 nF to ground")
# Every net has at least two ends, every small part two different ones
for net, ends in on.items():
    if not free(net) and net and not net.startswith("JTAG_"): check(len({r for r, _ in ends if not r.startswith("TP")}) >= 2, f"{net} leads nowhere")
for r, p in D.PARTS.items():
    if set(p.get("nets") or ()) == {"1", "2"}: check(pin[r, "1"] != pin[r, "2"], f"{r} is shorted")

print("\n".join("BAD: " + x for x in bad) or f"wiring: {done} checks ok")
sys.exit(bool(bad))
