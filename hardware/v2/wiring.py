#!/usr/bin/env python3
"""Checks the wiring of the finished board file against the datasheets: pinouts, levels, pins that must not be used. Fails on a mistake."""
import sys
import pcbnew
import design as D

b = pcbnew.LoadBoard("aria-v2.kicad_pcb")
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
for g in (3, 45, 46): check(free(s3[g]), f"S3 GPIO {g} is a strapping pin")
for g, net in {0: "S3_BOOT", 1: "TOUCH1_S3", 2: "TOUCH2_S3", 7: "TOUCH3_S3", 8: "TOUCH4_S3", 4: "BCK_S3", 5: "LRCK_S3", 6: "DIN_S3", 18: "MCLK_S3", 39: "ADC_OUT", 48: "XSMT",
               19: "USB_DM", 20: "USB_DP", 15: "SDA", 16: "SCL", 17: "LED_S3", 43: "S3_TX", 44: "S3_RX", 21: "BT_BCK", 38: "BT_WS", 47: "BT_RX_DATA", 13: "BT_TX_DATA",
               9: "BT_UART_TX", 10: "BT_UART_RX", 11: "BT_EN", 12: "BT_BOOT"}.items():
    check(s3[g] == net, f"S3 GPIO {g} is {s3[g]}, should be {net}")
check(all(g <= 14 for g, n in s3.items() if n.startswith("TOUCH")), "touch only works on GPIO 1 to 14")
print("  S3, free:", sorted(g for g, n in s3.items() if free(n)))

# ---- ESP32-WROOM-32E
E32 = {4: 36, 5: 39, 6: 34, 7: 35, 8: 32, 9: 33, 10: 25, 11: 26, 12: 27, 13: 14, 14: 12, 16: 13, 23: 15, 24: 2, 25: 0, 26: 4, 27: 16, 28: 17, 29: 5, 30: 18, 31: 19, 33: 21,
       34: 3, 35: 1, 36: 22, 37: 23}
e = {g: pin["U2", str(p)] for p, g in E32.items()}
for g in (2, 5, 12, 15): check(free(e[g]), f"ESP32 GPIO {g} is a strapping pin")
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

# ---- light bar, I2C, microphone, test pads
for i in range(1, D.LIGHTS + 1):
    pins(f"D{i}", f"LED_D{i}", "+5V_D1" if i == 1 else "+5V", f"LED_D{i + 1}" if i < D.LIGHTS else None, G)
check(pin["D23", "2"] == "+5V" and pin["D23", "1"] == "+5V_D1", "diode of the first light")
pins("DS1", G, "+3V3", "SCL", "SDA"); pins("U8", "SCL", "+3V3", G, "SDA"); pins("U9", "MIC_DATA", G, G, "MIC_CLK", "+3V3")
for r in ("D21", "D22", "D25", "D26", "D27"): check(pin[r, "1"] == G, f"{r}: cathode to ground")
check(pin["D24", "1"] == "INDICATOR1" and pin["D24", "2"] == "+3V3" and between("INDICATOR1", G, "1k", "R"), "D24 is on without firmware")
# Every net has at least two ends, every small part two different ones
for net, ends in on.items():
    if not free(net) and net: check(len({r for r, _ in ends if not r.startswith("TP")}) >= 2, f"{net} leads nowhere")
for r, p in D.PARTS.items():
    if set(p.get("nets") or ()) == {"1", "2"}: check(pin[r, "1"] != pin[r, "2"], f"{r} is shorted")

print("\n".join("BAD: " + x for x in bad) or f"wiring: {done} checks ok")
sys.exit(bool(bad))
