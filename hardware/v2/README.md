# Aria v2: one board, bare chips

71 × 77 mm, four layers, all parts on the top side. JLCPCB's Economic assembly places 104 small parts;
13 are soldered by hand. **Not built yet, and not to be ordered before the breadboard tests below.**

![Top view](preview/top.png)

(Parts without a 3D model show as outlines or bare pads: USB socket, buttons, jacks, lights, display, fuse.)

- **Front edge:** 13 RGB lights that shine forward, 4.5 mm apart, one exactly in the centre.
- **Behind them:** a ready-made 0.91 inch OLED module (128 × 32), its visible area centred, and a light sensor beside it.
- **Middle:** four touch springs in a row that press against the lid, for taps and swipes.
- **Back edge:** USB-C, a green status light for each of the two chips, RESET, BOOT, line-in, line-out.
- **Sides:** the two antennas, 70 mm apart, in cut-outs of the board.
- One USB-C port: power, USB audio and flashing. No cables or connectors inside.

| File | What |
| --- | --- |
| [preview/schematic.pdf](preview/schematic.pdf) | Circuit |
| [preview/assembly.pdf](preview/assembly.pdf) | Where every part goes: part numbers on page 1, values on page 2; blue = by hand |
| [preview/bom.csv](preview/bom.csv) | All parts with LCSC numbers |
| [preview/jlcpcb/](preview/jlcpcb) | The three files to upload to JLCPCB |
| [preview/board.step](preview/board.step) | 3D model for the case |
| `aria-v2.kicad_*` | KiCad files, **generated**: change `design.py`, run `./build.sh` |

## Before ordering

Each of these would mean a new board if it failed:

1. **Line-in:** PCM1808 on the same clocks as the DAC, with the master clock from GPIO 18. Measure its noise: the S3
   divides that clock from 160 MHz, unevenly (jitter of up to 6.25 ns).
2. **Bluetooth:** ESP32 as I2S master towards the S3, receiving and sending. On this board the control link
   is on the ESP32's UART0 (GPIO 1 and 3), not UART2 as on the 30-pin devkit.
3. **Touch:** the S3's own touch inputs (GPIO 1, 2, 7, 8) through plastic as thick as the lid, taps and swipes. Copper foil of
   about 11 × 15 mm under the lid, one piece on each spring, makes them stronger and closes the gaps.
4. **Plug detection:** GPIO 3 high with a plug in, low without.
5. **Display and light sensor:** on one I2C bus (GPIO 15, 16), addresses 0x3C and 0x23.
6. **Jacks (PJ-324M):** with a plug in, its tip beeps to pin 5, ring to 2, sleeve to 1. Without a plug, 4 and 5 are connected.
7. **Display module:** its pins must read GND, VCC, SCL, SDA (some modules have GND and VCC swapped, which destroys them); 38 × 12 mm.
8. **Springs:** at most 6 mm wide, with a pin that fits a 1 mm hole, and as tall as the gap to the lid.

## Ordering

At JLCPCB: upload the gerbers, choose 4 layers, 1.6 mm, then **PCB Assembly, Economic, top side**, and upload `bom.csv` and `cpl.csv`.

- **Check the preview.** Compare every chip's pin 1 with the red dots in `assembly.pdf` and turn what is wrong. The rotations
  in `cpl.csv` come from public lists and are not proven for U3, U5, U6, U7, U8, D1 to D13 and D21 to D23. J1, D21 and D22 must
  face the back edge, D1 to D13 the front edge.
- Every type of part that is neither "basic" nor "preferred" costs about $3 once per order (8 types here), so several boards at once are much
  cheaper each: estimated on 2026-12-23 at $51 for 2, $66 for 5 and $89 for 10, without the bare boards, shipping and taxes.

By hand: U1 and U2 (Economic does not take the modules), U4 (PCM5102A, from DigiKey or Mouser; PCM5102 fits as well; out of stock there), J6 and J7 (PJ-324M), four springs,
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

## Spare pads

| Pad | S3 (J9) | ESP32 (J10) |
| --- | --- | --- |
| 1, 2, 3 | GND, 5 V, 3.3 V | GND, 5 V, 3.3 V |
| 4, 5 | SDA, SCL: the bus of display and sensor, with pull-ups | GPIO 32, 33: its own I2C bus, no pull-ups on the board |
| 6 | GPIO 14 | GPIO 27 |

The two chips are not connected over I2C: they have I2S for audio and a UART for everything else, and a restart of the ESP32 could block
a shared bus and with it the display.

## Against noise

- Layer 2 is a ground plane without a single track; layer 3 is 3.3 V; ground fills the rest of the outer layers.
- Power converter and USB are on the left, DAC and ADC on the right with their own quiet regulator behind a bead.
- The DAC's charge-pump capacitors sit right at its pins, away from the outputs.
- The ESP32 has its own bead and capacitors, so its transmit bursts do not reach the audio supply directly.
- 33 Ω in the audio clocks at the S3 softens their edges.
- No copper areas within 4 mm of a spring, and no clock or audio line below one.
- Antennas: 3 mm of air around them and no copper or parts within 5 mm of the cut-outs. That is less than the 15 mm Espressif
  recommends; without the arms of the board around them they would reach a little further.

`check.py` measures what KiCad's own check does not know (length of the critical lines, touch and audio lines beside fast ones,
vias in pads, the antennas' place), and the build stops if a rule is broken.

## Lights

The status lights are on S3 GPIO 42 and ESP32 GPIO 4, on when the pin is high.

The first light runs on 4.3 V behind a diode (D23), so that the S3's 3.3 V count as a high level; it hands on a full level to the others.
All 13 at full white take about 0.47 A: the firmware must limit them on a computer's USB port.

## For the case

(0, 0) is the front left corner seen from the top, x to the right, y towards the back.

| What | Where |
| --- | --- |
| M3 holes | (4, 7), (67, 7), (4, 73), (67, 73). Nylon screws at the front: they are about 10 mm from the antennas. A post below the middle helps against pressing |
| Cut-outs | y = 14.3 to 38.4, 6.5 mm deep on both sides; the antennas end 0.4 mm inside the edge |
| USB-C | x = 14.3 |
| Status lights | x = 22.4 (S3), 25.3 (ESP32), about 0.3 mm above the board, shining out of the back edge |
| RESET, BOOT | x = 30.1, 36.6; 0.5 mm past the back edge, about 1 mm above the board: small holes, so that nobody presses them by accident |
| Line-in, line-out | x = 45.6, 57.7; thread 3.5 mm past the back edge |
| Touch springs | x = 17.5, 29.5, 41.5, 53.5; y = 42 |
| Display | visible area 22.4 × 5.6 mm, centre (35.5, 10.1); module from x = 16.7 to 54.7 and y = 4.9 to 16.9, top about 5 mm above the board |
| Light sensor | (57.5, 10.1): behind the display's window, with a wall towards the lights |
| Lights | x = 8.5 to 62.5 at the front edge; frosted strip 4 to 5 mm in front of them |

- The jacks are the tallest parts, about 6 mm above the board.
- No metal, metallic paint, metallic tint film or carbon-fibre filament around the antennas and the springs.
