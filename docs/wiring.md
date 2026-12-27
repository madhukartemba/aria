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
| 9–14 | On-board microSD slot (leave it empty in the full build below, which uses GPIO 9–13) |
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

## Full build (planned; of these parts the display and the line-in have firmware so far, and a VEML7700 in the place of the BH1750)

`hardware/s3/` is a board with all of this on it, with bare chips; it uses the same S3 pins, with a white power light
on GPIO 17 instead of the RGB light, holes for a knob on GPIO 40, 41 and 42, with a VEML7700 instead of the BH1750, plug detection on the ESP32 and six touch springs on GPIO 1, 2, 7, 8, 3 and 14 instead of the TTP224. Its ESP32 is wired to UART0 (GPIO 1, 3) and GPIO 0 (S3 GPIO 12) instead of UART2. This build is its test on a
breadboard.

`hardware/s3-modules/` is a board that takes exactly these modules, with some differences: no plug detection, and GPIO 12, 14 and 3 go to the ESP32's GPIO 0, RX0 and TX0, so that the S3 can program it. It adds a white LED on GPIO 41 and has no microphone.

Parts: S3-PRO, PCM5102 DAC, PCM1808 ADC (line-in), classic ESP32 30-pin devkit
(Bluetooth), 128×32 I2C OLED (SSD1306, usually sold as 0.91"), GY-302 (BH1750) light
sensor, TTP224 4-channel touch module, NeoPixel (WS2812), two 3.5 mm jacks, 5 V 2 A
USB-C supply. A speaker that only plays needs just the S3-PRO and the DAC.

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
| 9 | ESP32 GPIO 16 (RX2) | UART TX: control link and firmware updates |
| 10 | ESP32 GPIO 17 (TX2) | UART RX |
| 11 | ESP32 EN | Reset (drive open-drain) |
| 3 | Line-in jack, plug detect (optional, no firmware) | High with a plug in (internal pull-up); needs a jack with a switch (PJ-324M): switch (pin 4) through 1 kΩ to GPIO 3, 10 kΩ from left and from right to GND. Without a plug the switch connects the pin to the left input: low |
| 1, 2, 7, 8 | TTP224 outputs 1–4 | These pins could also sense bare copper pads |
| 15 | I2C SDA | OLED, BH1750 |
| 16 | I2C SCL | OLED, BH1750 |
| 17 | Red LED through 100 Ω | Optical output, see below. Took the place of the NeoPixel |
| 12, 14 | spare | |

### Link between the two boards

- **Audio: I2S** (4 wires: BCK, WS and one data line each way; ESP32 is the clock master).
  Bluetooth audio needs about 1.4 Mbit/s; I2S has plenty of headroom.
- **Control: UART** (S3 UART1 on GPIO 9/10, ESP32 UART2), about 1 Mbit/s, full duplex.
  Either side sends the moment something happens (Bluetooth state, volume), so there is no
  polling. Messages are framed (start byte, type, length, payload, CRC). UART2 is used
  because the devkit's USB chip sits on UART0.
- **Updates:** the ESP32 is flashed once over its own USB. After that the S3 sends new
  firmware over the UART and the running program writes it to a second app slot; if the
  new one does not start, it goes back to the old one. The ESP32's firmware ships inside
  Aria's update. (Its ROM bootloader is out of reach: 30-pin boards have no GPIO 0 pin.)
- **Recovery:** the first flash also puts a small updater in the `factory` partition, which is
  never overwritten. The S3 can always start it: it holds the UART line (ESP32 GPIO 16) low while
  pulsing EN, and the ESP32's bootloader then boots `factory`
  (`CONFIG_BOOTLOADER_FACTORY_RESET`, `..._NUM_PIN_FACTORY_RESET=16`, `BOOTLOADER_OTA_DATA_ERASE`).
  With that written and tested, the ESP32 can be soldered in without needing its USB again.
- **Bluetooth transmit:** Aria can also play *to* Bluetooth headphones or a Bluetooth
  speaker. The S3 sends the audio over the second data line (S3 GPIO 13 to ESP32
  GPIO 22) and the ESP32 streams it (A2DP source).
  - Receive or transmit, not both at once: ESP-IDF runs only one A2DP role at a time.
    Switching restarts the ESP32's A2DP, with a short gap.
  - ESP-IDF's built-in SBC codec transmits at 44.1 kHz only (up to bitpool 53, about
    328 kbit/s) and receives 44.1 and 48 kHz. AAC needs its external codec path; it has
    examples for both directions on the ESP32 (`a2dp_sink_stream_aac`, `a2dp_source_aac`).
  - Bluetooth adds delay, typically 100–300 ms depending on the headphones, so this
    output is not in sync with the line-out or other Arias unless that is compensated.
  - Not for linking Arias together; that goes over Wi-Fi (`docs/sync.md`).

### Classic ESP32 (Bluetooth)

| GPIO | Connects to | Notes |
| --- | --- | --- |
| 26, 25, 23 | S3 GPIO 21, 38, 47 | I2S out (ESP32 is master): BCK, WS, DATA |
| 22 | S3 GPIO 13 | I2S DATA in: audio to send over Bluetooth |
| 16, 17, EN | S3 GPIO 9, 10, 11 | UART2 and reset |
| VIN, GND | S3 5V, GND | Never connect its USB while it is powered from here |

TTP224: direct (momentary), active-high outputs, behind ~2 mm of plastic.

### I2C bus (S3 GPIO 15/16, 3.3 V)

| Address | Device |
| --- | --- |
| 0x23 | GY-302 / BH1750 light sensor (ADDR pin to GND or open; to 3.3 V it moves to 0x5C). Give it its own small window in the case, away from the OLED's glow |
| 0x3C | 128×32 OLED (SSD1306) |

Keep one set of pull-ups on the bus (the OLED module usually has them).

### Optical output

GPIO 17 → 100 Ω → red LED (clear, about 650 nm) → GND, or the LED between 3.3V and the resistor. Its tip sits straight at the end of a TOSLINK cable, whose
other end goes into a receiver's optical **input**. Works since 2026-12-25, with a red LED and a receiver. Turn it on in the web app: Settings → Optical output. It carries whatever plays, at Aria's volume.

### PCM1808 ADC

| Pin | Connects to |
| --- | --- |
| +5V and 3.3V | S3 5V and 3.3V: it needs both |
| GND | GND |
| FMT, MD0, MD1 | GND (I2S, slave mode) |
| SCK, BCK, LRC, OUT | S3 GPIO 18, 4, 5, 39 |
| LIN, RIN, GND | Line-in panel jack: tip, ring 1, ring 2 + sleeve (see below) |

Works since 2026-12-25 on the S3-PRO, with music. Turn it on in the web app: Settings → Line-in. Keep the input below about 1 V RMS
(the ADC is full at 3 V peak to peak), and never connect a speaker or amplifier output.

Measured with loose wires and LIN and RIN on GND: -85 dBFS A-weighted with Wi-Fi off, with quiet tones near 4.5 and 10 kHz; the
chip's data sheet promises -99. With Wi-Fi on, but not busy, `/status` shows about -76 dB (not weighted). If the module stays silent, check SCK:
without its master clock it sends only zeros. `linein.level_db` in `/status` shows what arrives.

Line-out panel jack: wire to the DAC's L/R/GND output pads, with shielded cable.

Both panel jacks are 4-pin TRRS (headset style). For ordinary stereo cables: tip = left,
ring 1 (next to the tip) = right, and **ring 2 and sleeve both to ground** (a stereo
plug's sleeve bridges the two). Use the ADC module's ground for line-in and the DAC
module's ground for line-out. To find the pins, plug in a stereo cable and beep each
pin against the plug's tip and ring. There is no plug-detect switch: Aria notices
line-in from the signal itself.
