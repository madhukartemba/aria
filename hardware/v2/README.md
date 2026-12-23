# Aria v2: one board, bare chips

58 × 67 mm, four layers, all parts on the top side, made for soldering by hand with a stencil and
hot air. **Not built yet, and not to be ordered before the breadboard tests below.**

![Top view](preview/top.png)

(USB socket, jacks, buttons, fuse and the three lights have no 3D model and show as outlines.)

- **Back edge:** USB-C, line-in, line-out. **Front edge:** three lights.
- **Middle:** four touch springs that press against the lid, or 6 × 6 mm buttons in the same places.
- **Radios:** the two antennas point away from each other, out of the left and right sides, about 70 mm apart.
- One USB-C port: power, USB audio and flashing. No cables or connectors inside.

| File | What |
| --- | --- |
| [preview/schematic.pdf](preview/schematic.pdf) | Circuit |
| [preview/assembly.pdf](preview/assembly.pdf) | Where every part goes: part numbers on page 1, values on page 2 |
| [preview/bom.csv](preview/bom.csv) | Parts list with LCSC numbers |
| [preview/board.step](preview/board.step) | 3D model for the case |
| `aria-v2.kicad_*` | KiCad files, **generated**: change `design.py`, run `./build.sh` |

`build.sh` also writes the files for the board maker, `out/aria-v2-gerbers.zip`.

## Before ordering

Each of these would mean a new board if it failed:

1. **Line-in:** PCM1808 on the same clocks as the DAC, with the master clock from GPIO 18.
2. **Bluetooth:** ESP32 as I2S master towards the S3, receiving and sending. On this board the control link
   is on the ESP32's UART0 (GPIO 1 and 3), not UART2 as on the 30-pin devkit.
3. **Touch:** the S3's own touch inputs (GPIO 1, 2, 7, 8) with a spring or a piece of foil behind plastic as thick as the lid.
4. **Plug detection:** GPIO 3 high with a plug in, low without.
5. **Jacks (PJ-324M):** with a plug in, its tip beeps to pin 5, ring to 2, sleeve to 1. Without a plug, 4 and 5 are connected.
6. **USB-C socket:** the footprint is for the GCT USB4110. Lookalikes differ, so use the one from ir_hub V3 and esp_click.
7. **Springs:** at most 6 mm wide, with a pin that fits a 1 mm hole, and as tall as the gap to the lid.

## Ordering the board

Four layers, 1.6 mm, 1 oz; colour as you like; **with a stencil** (top side only). Out of stock at JLCPCB on
2026-12-23: PCM5102A (get it from DigiKey or Mouser; PCM5102, PCM5101A and PCM5100A fit as well)
and WS2812B-2020 (LCSC and others; the lights can also be left out).

## Soldering

1. Paste through the stencil, place the parts with `assembly.pdf` next to you, small ones first. The red dots are pin 1.
2. Heat from below if possible (hot plate), otherwise hot air. The two modules need the most heat because of the
   ground pad under them. Keep hot air off the lights: they are the most sensitive part.
3. Look for bridges at the DAC, the ADC and the USB socket; remove them with flux and braid.
4. Before connecting power, measure to GND: 5 V (F1, right end), 3.3 V (J8, last pin) and 3.3 V audio (C5) must not be shorted.
5. Power up from a supply with a current limit, 5 V at 200 mA: 3.3 V at J8, 3.3 V at C5.
6. Jacks, and springs or buttons, last and by hand. J8 and J9 stay empty.

**First flash:** hold BOOT, tap RESET, flash over USB-C. After that USB-C is the speaker's USB audio, so later use
the web update, BOOT + RESET again, or a **3.3 V** serial adapter on J8 (GND, TX, RX; leave its 3.3 V pin open). The S3 programs
the ESP32 itself, even a blank one: it has the ESP32's UART0, EN and GPIO 0.

## Against noise

- Layer 2 is an unbroken ground plane without a single track; layer 3 is 3.3 V; ground fills the rest of the outer layers.
- Power converter and USB are on the left, DAC and ADC on the right with their own quiet regulator (LP5907) behind a bead.
- The DAC's charge-pump capacitors sit right at its pins, away from the outputs.
- The ESP32 has its own bead and capacitors, so its transmit bursts do not reach the audio supply directly.
- 33 Ω in the audio clocks at the S3 softens their edges.
- No copper areas within 4 mm of a spring, and no clock or audio line below one.

`check.py` measures what KiCad's own check does not know (length of the critical lines, touch and audio lines beside fast ones,
vias in pads, antennas past the edge), and the build stops if a rule is broken.

## For the case

(0, 0) is the front left corner seen from the top, x to the right, y towards the back.

| What | Where |
| --- | --- |
| M3 holes | (14, 4), (44, 4), (3.8, 62.8), (25.2, 62.8). The nuts of the jacks hold the right rear corner |
| USB-C | x = 14.6 at the back edge |
| Line-in, line-out | x = 37.2 and 51.6, thread 3.5 mm past the back edge |
| Touch springs | (20.25, 31.6), (37.75, 31.6), (20.25, 44.6), (37.75, 44.6) |
| Buttons, if used instead | x = 23.5 and 34.5, y = 31.6 and 44.6 |
| Lights | x = 24, 29 and 34 at the front edge, shining upwards: a light guide or thin plastic above them |
| Antennas | y = 8.5 to 26.5, sticking out 6 mm on the left and right |

- With the antennas it is 70 mm wide, so about 75 × 75 mm outside. The jacks are the tallest parts.
- Plastic only, no metallic paint. Leave a few millimetres of air at the antennas, and run no cable along the sides.
- The springs must touch the inside of the lid, which should be 1 to 2 mm thick there.

## Not on it

- **Display, light sensor:** left out on purpose; J9 has GND, 3.3 V, SCL and SDA for one.
- **Second USB port and serial chip:** BOOT and RESET, the web update and J8 do its job.
