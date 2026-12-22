# Wiring: Edgehax S3-PRO (ESP32-S3-WROOM-1 N16R8) → PCM5102 DAC

| PCM5102 pin | S3-PRO pin | Notes |
| --- | --- | --- |
| VIN | 5V | Left header, 2nd from bottom. The module has its own 3.3 V regulators, so 5 V is fine and keeps the analog supply away from the ESP's 3.3 V rail. |
| GND | G | Any ground pin |
| BCK | IO4 | Bit clock |
| LCK (labelled RCK on some modules) | IO5 | Left/right word clock |
| DIN | IO6 | Audio data |
| SCK | GND | **Must be grounded.** Easiest: solder the small SCK bridge on the *front* of the module, next to the SCK pin. On our unit a jumper wire from SCK to G was not enough (likely poor contact) and the DAC stayed completely silent until the front bridge was soldered. |

IO4, IO5 and IO6 sit next to each other near the top of the left header.

## Bring-up result (2026-12-21)

Silent with everything else right (wiring verified, both BCK/DIN orders and 16/32-bit slots tried via `/i2s`). Soldering the front SCK bridge fixed it immediately.

## PCM5102 jumpers (pads on the back of the module)

Reference photo of a correctly bridged board: https://github.com/dwhinham/mt32-pi/wiki/GY-PCM5102-DAC-module
Each label reads "H<n>L": the outer pad on the H side of the label is 3.3 V, on the L side GND; the middle pad is the signal. H3 is bridged to H, the others to L.

Most purple PCM5102 modules have four 3-pad jumpers marked H1L–H4L. **Some ship unbridged (ours did); then the DAC is silent until they are set.** In each group the middle pad is the signal, one outer pad is H (3.3 V) and the other L (GND). Check them with a meter (XSMT ≈ 0 Ω to A3V3; FLT, DEMP, FMT ≈ 0 Ω to AGND):

| Pad | Signal | Set to | Meaning |
| --- | --- | --- | --- |
| H1L | FLT | L | Normal-latency filter |
| H2L | DEMP | L | De-emphasis off |
| H3L | XSMT | **H** | Soft mute **off**. If this is low or floating, there's no sound. |
| H4L | FMT | L | I2S format |

Some modules ship with these unsoldered. If the boot chime is silent and everything else looks right, check H3L/XSMT first. On modules that bring FLT/DEMP/XSMT/FMT out to header pins instead, wire XSMT to 3.3 V and the other three to GND.

## Pins to avoid on this board

| GPIO | Used for |
| --- | --- |
| 9–14 | On-board microSD slot (leave it empty in the full build below: GPIO 9–13 go to the Bluetooth ESP32) |
| 19, 20 | Native USB, the port marked "PROG": the USB speaker ("Aria"), or "Espressif USB JTAG/serial" when USB audio is turned off |
| 35–37 | Octal PSRAM (N16R8) |
| 40, 41, 42 | Orange, white and green LEDs (white and green are used for status) |
| 0, 3, 45, 46 | Strapping pins |
| 43, 44 | UART0, through the USB-serial chip on the port marked "UART": logs and flashing |

## Output

The 3.5 mm jack is line level. It can drive headphones but is best fed into powered speakers or an amplifier.

## Optional: DAC soft mute (removes clicks at start/stop and rate changes)

The firmware drives the PCM5102's XSMT (soft mute) pin on GPIO 48
(`CONFIG_ARIA_DAC_MUTE_GPIO`, -1 to disable): unmuted while audio plays,
muted after 2 s of silence and around sample-rate changes.

1. Remove the H3 bridge (middle pad to the H / 3.3 V pad), so XSMT is no
   longer tied high. Leave H1, H2, H4 and the front SCK bridge alone.
2. Wire the module's XMT pin (second header row; or H3's middle pad) to GPIO 48.
3. Add 47 kΩ from XMT to GND, so the DAC stays muted while the S3 boots.

Without the mod (H3 still bridged) nothing changes: GPIO 48 is driven
but unconnected. After step 1 the DAC is silent unless this firmware runs.

## Full build (planned; firmware for these parts not written yet)

Parts: S3-PRO, PCM5102 DAC, PCM1808 ADC (line-in), classic ESP32 **38-pin** devkit
(DevKitC layout; it must have a GPIO 0 pin, which 30-pin boards usually lack, for
updates from the S3) as Bluetooth receiver and for the front-panel inputs, IR receiver, 128×32 I2C OLED (SSD1306,
usually sold as 0.91"), GY-302 (BH1750) light sensor, 2× TTP224 touch modules (8 pads
in a row, used as one swipe/tap surface), NeoPixel (WS2812), two 3.5 mm panel jacks,
5 V 2 A USB-C supply.

### S3-PRO

| GPIO | Connects to | Notes |
| --- | --- | --- |
| 4 | DAC BCK, ADC BCK | Shared bit clock (I2S0 full duplex) |
| 5 | DAC LCK, ADC LRC | Shared word clock |
| 6 | DAC DIN | |
| 18 | ADC SCK | Master clock (256 × fs) for the PCM1808 |
| 39 | ADC OUT | Line-in audio data |
| 48 | DAC XMT | Soft mute, 47 kΩ to GND (see above) |
| 21 | ESP32 GPIO 26 | Bluetooth audio link BCK (I2S1, S3 is slave) |
| 38 | ESP32 GPIO 25 | Audio link WS |
| 47 | ESP32 GPIO 23 | Audio link DATA, ESP32 to S3 (Bluetooth receive) |
| 13 | ESP32 GPIO 22 | Audio link DATA, S3 to ESP32 (Bluetooth transmit) |
| 15 | I2C SDA | OLED, BH1750 |
| 16 | I2C SCL | OLED, BH1750 |
| 9 | ESP32 GPIO 3 (RX0) via 1 kΩ | UART TX to the ESP32: control link, and firmware updates through its ROM bootloader |
| 10 | ESP32 GPIO 1 (TX0) via 1 kΩ | UART RX from the ESP32 |
| 11 | ESP32 EN | Reset (drive open-drain) |
| 12 | ESP32 GPIO 0 | BOOT (drive open-drain; held low only while updating it) |
| 17 | NeoPixel DIN via 330 Ω | First LED within ~10 cm |
| 1, 2, 7, 8, 14 | spare | |

Leave the ESP32's USB unplugged while it is wired to GPIO 9/10: its USB chip
sits on the same serial lines. USB is only needed for the very first flash.

### Link between the two boards

- **Audio: I2S** (4 wires: BCK, WS and one data line each way; ESP32 is the clock master). Bluetooth audio needs about
  1.4 Mbit/s; I2S has plenty of headroom.
- **Control: UART** on the programming lines (S3 UART1 on GPIO 9/10, ESP32 UART0),
  about 1 Mbit/s, full duplex. Either side sends the moment something happens (touch,
  IR, Bluetooth state, volume), so there is no polling. Messages are framed (start
  byte, type, length, payload, CRC); the S3 ignores anything else, such as the boot
  text the ESP32's ROM prints at reset.
- **Updates:** the S3 holds BOOT low, pulses EN and writes the new firmware through
  the ROM bootloader on the same UART (Espressif's `esp-serial-flasher`), then
  resets it. The ESP32's firmware ships inside Aria's update and lives in its own
  partition on the S3's flash; the S3 reflashes it when the versions differ. The ROM
  bootloader cannot be erased, so an interrupted update is simply retried.
- **Bluetooth transmit:** Aria can also play *to* Bluetooth headphones or a Bluetooth
  speaker. The S3 sends the audio over the second data line (S3 GPIO 13 to ESP32
  GPIO 22) and the ESP32 streams it (A2DP source).
  - Receive or transmit, not both at once: ESP-IDF runs only one A2DP role at a time.
    Switching restarts the ESP32's A2DP, with a short gap.
  - The built-in codec is SBC (compressed, 44.1 or 48 kHz).
  - Bluetooth adds delay, typically 100–300 ms depending on the headphones, so this
    output is not in sync with the line-out or other Arias unless that is compensated.
  - Not for linking Arias together; that goes over Wi-Fi.

### Classic ESP32 (Bluetooth and front panel)

| GPIO | Connects to | Notes |
| --- | --- | --- |
| 26, 25, 23 | S3 GPIO 21, 38, 47 | I2S out (ESP32 is master): BCK, WS, DATA |
| 22 | S3 GPIO 13 | I2S DATA in: audio to send over Bluetooth |
| 1, 3, EN, 0 | S3 GPIO 10, 9, 11, 12 | UART0: control link with the S3, and firmware updates from it. The ESP32's console must not use UART0 |
| 34, 35, 36, 39 | Touch module A, pads 1–4 | Input-only pins |
| 13, 14, 27, 32 | Touch module B, pads 1–4 | |
| 33 | IR receiver OUT | TSOP38238 / VS1838B, powered from 3.3 V |
| VIN, GND | S3 5V, GND | |

Touch modules: fast mode, multi-key, direct (momentary), active-high; butt
the two boards edge to edge behind ~2 mm of plastic.

### I2C bus (S3 GPIO 15/16, 3.3 V)

| Address | Device |
| --- | --- |
| 0x23 | GY-302 / BH1750 light sensor (ADDR pin to GND or open; to 3.3 V it moves to 0x5C). Give it its own small window in the case, away from the OLED's glow |
| 0x3C | 128×32 OLED (SSD1306) |

Keep one set of pull-ups on the bus (the OLED module usually has them).

### PCM1808 ADC

| Pin | Connects to |
| --- | --- |
| +5V / 3.3V | S3 5V / 3.3V (check your module's labels) |
| GND | GND |
| FMT, MD0, MD1 | GND (I2S, slave mode) |
| SCK, BCK, LRC, OUT | S3 GPIO 18, 4, 5, 39 |
| LIN, RIN, GND | Line-in panel jack: tip, ring 1, ring 2 + sleeve (see below) |

Line-out panel jack: wire to the DAC's L/R/GND output pads, with shielded cable.

Both panel jacks are 4-pin TRRS (headset style). For ordinary stereo cables: tip = left,
ring 1 (next to the tip) = right, and **ring 2 and sleeve both to ground** (a stereo
plug's sleeve bridges the two). Use the ADC module's ground for line-in and the DAC
module's ground for line-out. To find the pins, plug in a stereo cable and beep each
pin against the plug's tip and ring. There is no plug-detect switch: Aria notices
line-in from the signal itself.
