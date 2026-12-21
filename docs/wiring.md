# Wiring: Edgehax S3-PRO (ESP32-S3-WROOM-1 N16R8) → PCM5102 DAC

| PCM5102 pin | S3-PRO pin | Notes |
| --- | --- | --- |
| VIN | 5V | Left header, 2nd from bottom. The module has its own 3.3 V regulators, so 5 V is fine and keeps the analog supply away from the ESP's 3.3 V rail. |
| GND | G | Any ground pin |
| BCK | IO4 | Bit clock |
| LCK (labelled RCK on some modules) | IO5 | Left/right word clock |
| DIN | IO6 | Audio data |
| SCK | GND | **Must be tied to GND** (or bridged on the board's SCK pad). Grounding SCK makes the DAC build its master clock from BCK; left floating, the output is often silent or crackly. |

IO4, IO5 and IO6 sit next to each other near the top of the left header.

## PCM5102 jumpers (pads on the back of the module)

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
| 9–14 | On-board microSD slot |
| 19, 20 | Native USB (the port marked "USB") |
| 35–37 | Octal PSRAM (N16R8) |
| 40, 41, 42 | Orange, white and green LEDs (white and green are used for status) |
| 0, 3, 45, 46 | Strapping pins |
| 43, 44 | UART0 (the port marked "UART") |

## Output

The 3.5 mm jack is line level. It can drive headphones but is best fed into powered speakers or an amplifier.
