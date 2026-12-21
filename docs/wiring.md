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
| 9–14 | On-board microSD slot |
| 19, 20 | Native USB (the port marked "USB") |
| 35–37 | Octal PSRAM (N16R8) |
| 40, 41, 42 | Orange, white and green LEDs (white and green are used for status) |
| 0, 3, 45, 46 | Strapping pins |
| 43, 44 | UART0 (the port marked "UART") |

## Output

The 3.5 mm jack is line level. It can drive headphones but is best fed into powered speakers or an amplifier.

## Optional: DAC soft mute (removes clicks at start/stop and rate changes)

The firmware drives the PCM5102's XSMT (soft mute) pin on GPIO 48
(`CONFIG_WA_DAC_MUTE_GPIO`, -1 to disable): unmuted while audio plays,
muted after 2 s of silence and around sample-rate changes.

1. Remove the H3 bridge (middle pad to the H / 3.3 V pad), so XSMT is no
   longer tied high. Leave H1, H2, H4 and the front SCK bridge alone.
2. Wire the module's XMT pin (second header row; or H3's middle pad) to GPIO 48.
3. Add 47 kΩ from XMT to GND, so the DAC stays muted while the S3 boots.

Without the mod (H3 still bridged) nothing changes: GPIO 48 is driven
but unconnected. After step 1 the DAC is silent unless this firmware runs.
