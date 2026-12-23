# Aria v1: one board, bare chips

71 × 77 mm, four layers, all parts on the top side. JLCPCB's Economic assembly places 113 small parts;
15 are soldered by hand, and the light bar, light sensor and microphone are left off to save money (see [Ordering](#ordering)). **Not built yet, and not to be ordered before the breadboard tests below.**

![Top view](preview/top.png)

(Parts without a 3D model show as outlines or bare pads: USB socket, buttons, jacks, lights, display, fuse.)

This describes the full board. As ordered now, the places of the 15 RGB lights, the light sensor and the microphone stay empty.

- **Front edge:** 15 RGB lights that shine forward, 4.58 mm apart, one exactly in the centre; the outer two follow the round corners.
- **Behind them:** a ready-made 0.91 inch OLED module (128 × 32), its visible area centred, with no parts below it, and three free white
  indicator lights.
- **Front corners:** left a light sensor that looks out sideways, right a microphone that hears through a hole in the board from below.
- **Middle:** six touch springs in a cross that press against the lid, for taps, sliding and swipes in all four directions.
- **Back edge:** power light, USB-C, RESET, BOOT, light, line-in, line-out, light. All white lights can be dimmed.
- **Sides:** the two antennas, 70 mm apart, in cut-outs of the board with rounded corners.
- **Underside:** labelled test pads for USB, power, audio and both chips.
- One USB-C port: power, USB audio and flashing. No cables or connectors inside.

The S3 does Wi-Fi, USB, audio, touch, display, light sensor and the light bar. The ESP32 does Bluetooth and the small jobs: the white lights,
plug detection of both jacks, what the charger can deliver (voltage on CC1 and CC2), the 5 V rail and the microphone.

| File | What |
| --- | --- |
| [preview/schematic.pdf](preview/schematic.pdf) | Circuit |
| [preview/assembly.pdf](preview/assembly.pdf) | Where every part goes: part numbers on page 1, values on page 2; blue = by hand |
| [preview/bom.csv](preview/bom.csv) | All parts with LCSC numbers |
| [preview/jlcpcb/](preview/jlcpcb) | The three files to upload to JLCPCB |
| [preview/board.step](preview/board.step) | 3D model for the case |
| `aria-v1.kicad_*` | KiCad files, **generated**: change `design.py`, run `./build.sh` |

## Before ordering

Each of these would mean a new board if it failed:

1. **Line-in:** PCM1808 on the same clocks as the DAC, with the master clock from GPIO 18. Measure its noise: the S3
   divides that clock from 160 MHz, unevenly (jitter of up to 6.25 ns).
2. **Bluetooth:** ESP32 as I2S master towards the S3, receiving and sending. On this board the control link
   is on the ESP32's UART0 (GPIO 1 and 3), not UART2 as on the 30-pin devkit.
3. **Touch:** the S3's own touch inputs (GPIO 1, 2, 7, 8, 3, 14) through plastic as thick as the lid, taps and swipes. Copper foil of
   about 10 × 10 mm under the lid, one piece on each spring, makes them stronger and closes the gaps.
4. **Plug detection:** ESP32 GPIO 33 (line-in) and 32 (line-out) with their pull-ups: high with a plug in, low without.
5. **Display and light sensor (VEML7700, if fitted):** on one I2C bus (GPIO 15, 16), addresses 0x3C and 0x10.
6. **Jacks (PJ-324M):** with a plug in, its tip beeps to pin 5, ring to 2, sleeve to 1. Without a plug, 4 and 5 are connected.
7. **Display module:** its pins must read GND, VCC, SCL, SDA (some modules have GND and VCC swapped, which destroys them); 38 × 12 mm.
8. **Springs:** at most 6 mm wide, with a pin that fits a 1 mm hole, and as tall as the gap to the lid.

## Ordering

At JLCPCB: upload the gerbers, choose 4 layers, 1.6 mm, then **PCB Assembly, Economic, top side**, and upload `bom.csv` and `cpl.csv`.

- **Check the preview.** Compare every chip's pin 1 with the red dots in `assembly.pdf` and turn what is wrong. The rotations
  in `cpl.csv` come from public lists and are not proven for U3, U5 to U9 and any LED or diode. J1 must
  face the back edge; if fitted, D1 to D15 the front edge, U8 the left edge, and U9 with its hole towards the back.
- Every type of part that is neither "basic" nor "preferred" costs about $3 once per order (5 types here), so several boards at once are much
  cheaper each: estimated on 2026-12-23 at about $41 for 5, without the bare boards ($8), shipping and taxes
  (with the light bar, light sensor, microphone and the earlier USB-C socket it was $72).
- If U9 is fitted, do not have the board washed: it is a microphone with an open hole.
- **Left off to save money:** D1 to D15, U8 and U9. Their pads and small parts are still there: take them out of `FACTORY_SKIP` in `design.py`
  to have them placed again. The firmware must do without them.

By hand: U1 and U2 (Economic does not take the modules), U4 (PCM5102A, from DigiKey or Mouser; PCM5102 fits as well; out of stock there), J6 and J7 (PJ-324M), six springs,
F1, SW1 and SW2 (only to save their fees; take them out of `FACTORY_SKIP` in `design.py` otherwise), DS1 (the usual 0.91 inch SSD1306 module with 4 pins, printed "JMD0.91A", or HS91L02W2C01).

## Soldering

1. **U4 first**, while there is room: flux, one corner pin, check that all pins sit on their pads, then the rest; remove bridges with braid.
2. **U1 and U2:** a thin layer of paste on the pads and a little on the ground pad, then hot air from above, better with heat from below. Keep the hot air off
   the lights and the USB socket (kapton tape).
3. Before connecting power, measure to GND: 5 V (F1, right end), 3.3 V (J8, last pin) and 3.3 V audio (C5) must not be shorted.
4. Power up from a supply with a current limit, 5 V at 200 mA: 3.3 V at J8, 3.3 V at C5.
5. Flash and test, then the jacks and the springs. (F1, SW1 and SW2 come before step 3: without F1 the board has no power.)
6. **Display last:** its pins come out of its back. Push it in until the plastic strip touches the board, GND towards the back edge, solder
   the pins from below and trim them.

**First flash:** hold BOOT, tap RESET, flash over USB-C. After that USB-C is the speaker's USB audio, so later use
the web update, BOOT + RESET again, or a **3.3 V** serial adapter on J8 (GND, TX, RX; leave its 3.3 V pin open). The S3 programs
the ESP32 itself, even a blank one: it has the ESP32's UART0, EN and GPIO 0.

## Pins

| ESP32 GPIO | Job |
| --- | --- |
| 26, 25, 23, 22; 1, 3, 0, EN | Audio link; control link and flashing by the S3 |
| 14, 13 | Microphone clock and data (PDM). It needs I2S0, so the audio link must use I2S1 |
| 33, 32 | Plug in line-in, line-out (pull-up on; low = no plug) |
| 36, 39 | CC1, CC2: the higher one tells the charger's limit: about 0.4 V 0.5 A, 0.9 V 1.5 A, 1.7 V 3 A |
| 34 | 5 V rail × 0.353 |
| 4, 21 | Lights beside line-in and line-out |
| 18 | Power light, **inverted:** on without firmware, off when high |
| 19, 16, 17 | Indicator lights 1 to 3 |

S3: as in `docs/wiring.md`, but 3 and 14 are touch springs and 42 is free; light bar on 17. Free: 40, 41, 42. ESP32, free: 27, 35 (and the strapping pins 2, 5, 12, 15).

## Against noise

- Layer 2 is a ground plane without a single track; layer 3 is 3.3 V; ground fills the rest of the outer layers.
- Power converter and USB are on the left, DAC and ADC on the right with their own quiet regulator behind a bead.
- The DAC's charge-pump capacitors sit right at its pins, away from the outputs.
- The ESP32 has its own bead and capacitors, so its transmit bursts do not reach the audio supply directly.
- The lights draw their current in pulses at 1 kHz, an audible frequency, from the same 5 V as the ADC: 10 Ω and 54 µF in front of the ADC take
  more than half of it away. The firmware should still dim the light bar while line-in is in use.
- At most 47 µF on 3.3 V: the converter is not stable with more.
- 33 Ω in the audio clocks at the S3 softens their edges.
- No copper areas within 3.5 mm of a spring, and no clock or audio line below one. Touch lines keep 4 times the usual distance from all
  others and run beside switching lines or each other for at most 5 mm.
- Analog audio stays on the top layer next to the ground plane as far as possible; the wires of the dimmed lights keep 0.4 mm away from it. The
  firmware should dim those lights at 25 kHz or more, which nobody can hear.
- With nothing plugged into line-out, the firmware should mute the DAC.
- Antennas: 3 mm of air around them and no copper or parts within 4 mm of the cut-outs. That is less than the 15 mm Espressif
  recommends; without the arms of the board around them they would reach a little further.

`wiring.py` compares every connection with the datasheets (pinouts, levels, pins that must not be used). `check.py` measures what KiCad's own check does not know (length of the critical lines, touch and audio lines beside fast ones,
vias in pads, the antennas' place), and the build stops if a rule is broken.

## Lights

The first light of the bar runs on 4.3 V behind a diode (D23), so that the S3's 3.3 V count as a high level; it hands on a full level to the
others. All 15 at full white take about 0.54 A: the firmware must limit them to what the charger offers.

## For the case

(0, 0) is the front left corner seen from the top, x to the right, y towards the back.

| What | Where |
| --- | --- |
| M3 holes | (7.2, 7.5), (63.8, 7.5), (4, 70.5), (67, 70.5). Nylon screws at the front: they are about 10 mm from the antennas. A post below the middle helps against pressing |
| Cut-outs | y = 14.3 to 38.4, 6.5 mm deep on both sides; corners rounded by 1.5 mm; the antennas end 0.4 mm inside the edge |
| USB-C | x = 14.6; its mouth is 1.45 mm past the back edge, level with the outside of a 1.5 mm wall |
| Power light, lights beside the jacks | x = 6.8; 38.05 and 64.25; about 1.6 mm inside the back edge, shining upwards: a hole in the back wall just above the board, better with a piece of clear filament |
| RESET, BOOT | x = 26.6, 33.5; 0.5 mm past the back edge, about 1 mm above the board: small holes, so that nobody presses them by accident |
| Line-in, line-out | x = 45.0, 57.3; thread 3.6 mm past the back edge, so that the nut holds the board to a wall of 1.5 mm |
| Touch springs | row: x = 19, 30, 41, 52 at y = 41.5; up (35.5, 31.7), down (35.5, 51.3) |
| Display | visible area 22.4 × 5.6 mm, centre (35.5, 10.1); module from x = 16.7 to 54.7 and y = 4.9 to 16.9, top about 5 mm above the board |
| Light sensor | left side, y = 4.6 to 11.4, centre 8.0 and about 2 mm above the board: a slit in the side wall, with a wall towards the lights |
| Microphone | hole at (69.0, 7.9), open to the underside: a 1.5 mm hole in the bottom of the case, sealed to the board with a ring of soft foam, and feet of 2 mm |
| Indicator lights | x = 28.5, 35.5, 42.5; y = 21 |
| Lights | x = 8 to 63 along the front edge plus one at each corner, turned by 30 degrees; frosted strip 4 to 5 mm in front of them |

- The jacks are the tallest parts, about 6 mm above the board.
- No metal, metallic paint, metallic tint film or carbon-fibre filament around the antennas and the springs.
