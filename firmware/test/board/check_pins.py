#!/usr/bin/env python3
"""Do the pins in this test program and in Aria's firmware match the board? Compares them with hardware/s31/design.py. Plain Python."""
import pathlib, re, sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "hardware/s31"))
import design

module = design.PARTS["U1"]
nets = {name: net for name, net in module["by_name"].items()}
pads = {name: i + 1 for i, name in enumerate(module["symbol"]) if name != "GND"}
wrong = []

seen = set()
for gpio, pad, net in re.findall(r"\{(\d+), (\d+), PIN_\w+, \"(\w+)\"\}", (HERE / "main/pins.h").read_text()):
    name = f"IO{gpio}"
    seen.add(name)
    if nets.get(name) != net or pads.get(name) != int(pad):
        wrong.append(f"pins.h: GPIO {gpio} is {net} at pad {pad}, on the board {nets.get(name)} at pad {pads.get(name)}")
left_out = {n for n in nets if n.startswith("IO")} - seen - {"IO33", "IO34"}
if left_out:
    wrong.append(f"pins.h: missing {sorted(left_out)}")

# net on the board: option of the firmware
OPTIONS = {"BCK_MCU": "ARIA_I2S_BCK_GPIO", "LRCK_MCU": "ARIA_I2S_WS_GPIO", "DIN_MCU": "ARIA_I2S_DOUT_GPIO", "XSMT": "ARIA_DAC_MUTE_GPIO",
           "MCLK_MCU": "ARIA_LINE_IN_MCLK_GPIO", "ADC_OUT": "ARIA_LINE_IN_DATA_GPIO", "OPTICAL": "ARIA_OPTICAL_GPIO",
           "SDA": "ARIA_I2C_SDA_GPIO", "SCL": "ARIA_I2C_SCL_GPIO", "LINE_DETECT": "ARIA_PLUG_IN_GPIO",
           "OUT_DETECT": "ARIA_PLUG_OUT_GPIO", "5V_SENSE": "ARIA_SUPPLY_GPIO", "CC1_SENSE": "ARIA_CC1_GPIO", "CC2_SENSE": "ARIA_CC2_GPIO",
           "KNOB_A": "ARIA_KNOB_A_GPIO", "KNOB_B": "ARIA_KNOB_B_GPIO", "KNOB_PUSH": "ARIA_KNOB_PUSH_GPIO",
           "MIC_CLK_MCU": "ARIA_MIC_CLK_GPIO", "MIC_DATA": "ARIA_MIC_DATA_GPIO"}
kconfig = (ROOT / "firmware/main/Kconfig.projbuild").read_text()
gpio_of = {net: int(name[2:]) for name, net in nets.items() if name.startswith("IO")}
for net, option in OPTIONS.items():
    m = re.search(rf"config {option}\n(?:(?!\n    config ).)*?default (-?\d+)(?: if IDF_TARGET_ESP32S31)?\n", kconfig, re.S)
    if not m or int(m[1]) != gpio_of[net]:
        wrong.append(f"Kconfig: {option} is {m and m[1]}, {net} is on GPIO {gpio_of[net]}")

# the lights: leds_rgb.c has them as lists
lights = (ROOT / "firmware/main/leds_rgb.c").read_text()
def numbers(name):
    return [int(n) for n in re.findall(r"\d+", re.search(rf"{name}\[\w*\] = \{{([^}}]*)\}}", lights)[1])]
used = numbers("PINS") + [int(re.search(r"#define POWER_BLUE (\d+)", lights)[1])] + numbers("MIC")
print("lights:", ", ".join(f"{g} {nets.get(f'IO{g}')}" for g in used))
if len(used) != 12 or any("LIGHT" not in nets.get(f"IO{g}", "") for g in used):
    wrong.append("leds_rgb.c: the lights are on other pins")

print("\n".join(wrong) or f"ok: {len(seen)} pins of the test program and {len(OPTIONS)} of the firmware match the board")
sys.exit(bool(wrong))
