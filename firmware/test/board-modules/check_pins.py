#!/usr/bin/env python3
"""Do the pins in this test program and in Aria's firmware match hardware/s3-modules? Compares them with its design.py. Plain Python."""
import pathlib, re, sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "hardware/s3-modules"))
import design

def pins_of(ref):                       # name of the pin: net
    part = design.PARTS[ref]
    names = {pad[0]: pad[1] for pad in design.MODULES[part["fp"].split(":")[1]]["pads"]}
    return {names[number]: net for number, net in part["nets"].items() if net}

s3, esp32, wrong = pins_of("U1"), pins_of("U2"), []
gpio_of = {net: int(name[2:]) for name, net in s3.items() if name.startswith("IO")}

found = {net: int(gpio) for gpio, net in re.findall(r'\{(\d+), PIN_\w+, "(\w+)"', (HERE / "main/pins.h").read_text())}
for net in sorted(set(found) | set(gpio_of)):
    if found.get(net) != gpio_of.get(net):
        wrong.append(f"pins.h: {net} is on GPIO {found.get(net)}, on the board on {gpio_of.get(net)}")

OPTIONS = {"BCK": "I2S_BCK", "LRCK": "I2S_WS", "DAC_DIN": "I2S_DOUT", "XSMT": "DAC_MUTE", "MCLK": "LINE_IN_MCLK", "ADC_OUT": "LINE_IN_DATA",
           "OPTICAL": "OPTICAL", "SDA": "I2C_SDA", "SCL": "I2C_SCL", "LIGHT_ON": "LED_PLAY",
           "TOUCH1": "TOUCH_1", "TOUCH2": "TOUCH_2", "TOUCH3": "TOUCH_3", "TOUCH4": "TOUCH_4",
           "BT_TX_DATA": "RADIO_TX", "BT_RX_DATA": "RADIO_RX", "BT_BCK": "RADIO_RTS", "BT_WS": "RADIO_CTS", "BT_UART_RX": "RADIO_SAY",
           "BT_EN": "RADIO_EN", "BT_IO0": "RADIO_IO0", "BT_BOOT_TX": "RADIO_BOOT_TX", "BT_BOOT_RX": "RADIO_BOOT_RX"}
kconfig = (ROOT / "firmware/main/Kconfig.projbuild").read_text()
for net, name in OPTIONS.items():
    block = re.search(rf"config ARIA_{name}_GPIO\n(.*?)(?=\n    (?:config|menu|choice|endmenu)|\Z)", kconfig, re.S)
    values = re.findall(r"default (-?\d+)(?: if (\w+))?", block[1]) if block else []
    value = next((int(v) for v, only in values if only in ("", "ARIA_BOARD_MODULES")), None)
    if value != gpio_of[net]:
        wrong.append(f"Kconfig: ARIA_{name}_GPIO is {value}, {net} is on GPIO {gpio_of[net]}")
left = set(gpio_of) - set(OPTIONS) - {"BT_UART_TX"}      # to the ESP32's RX2: not needed so far
if left:
    wrong.append(f"on the board, but unknown to the firmware: {sorted(left)}")

# The other end: the ESP32's program and the registers this test uses
radio = (ROOT / "firmware/radio/main/radio.c").read_text() + (ROOT / "firmware/radio/sdkconfig.defaults").read_text()
test = (HERE / "main/board_modules_test.c").read_text()
for s3_pin, esp in re.findall(r"\{(\d+), (\d+), (?:true|false), 0x", test):
    net = {v: k for k, v in gpio_of.items()}[int(s3_pin)]
    pin = {"RX2": 16, "TX2": 17}
    there = [pin.get(name, int(name[1:]) if name[1:].isdigit() else -1) for name, n in esp32.items() if n == net]
    if there != [int(esp)]:
        wrong.append(f"the test: GPIO {s3_pin} goes to the ESP32's {there}, not {esp}")
for net, at in {"BT_TX_DATA": 22, "BT_RX_DATA": 23, "BT_BCK": 26, "BT_WS": 25, "BT_UART_RX": 17}.items():
    if not re.search(rf"\b{at}\b", radio):
        wrong.append(f"radio.c does not use its GPIO {at} ({net})")

print("\n".join(wrong) or f"ok: {len(found)} pins of the test program and {len(OPTIONS)} of the firmware match the board")
sys.exit(bool(wrong))
