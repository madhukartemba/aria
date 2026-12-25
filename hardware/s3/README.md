# Aria S3: one board, bare chips

71 × 77 mm, four layers, all parts on the top side. JLCPCB's Economic assembly places 110 parts;
15 are soldered by hand. **Not built yet, and not to be ordered before the breadboard tests below.**

![Top view](preview/top.png)

(Parts without a 3D model show as outlines or bare pads: USB socket, buttons, jacks, display, fuse.)

- **Front edge:** six indicator lights, 4 mm apart, shining upwards, on the right for somebody in front of the device. From left to right for that person:
  microphone (yellow), Wi-Fi, Bluetooth, USB, line-in, group (white). The firmware decides what they mean. The other half of the edge is free, so that the
  display can also go into the case's front, on four wires.
- **Behind them:** a ready-made 0.91 inch OLED module (128 × 32), its visible area centred, with no parts below it.
- **Front corners:** left a light sensor that looks out sideways, right a microphone that hears through a hole in the board from below.
- **Middle:** six touch springs in a cross that press against the lid, for taps, sliding and swipes in all four directions.
- **Back edge:** power light, USB-C, RESET, BOOT, light, line-in, line-out, light. All lights can be dimmed.
- **Sides:** the two antennas, 70 mm apart, in cut-outs of the board with rounded corners.
- **Underside:** labelled test pads for USB, power, audio and both chips.
- One USB-C port: power, USB audio and flashing. No cables or connectors inside, unless you add a knob.
- **Left of the lowest spring:** four holes for wires to a knob (J9), an EC11 encoder in the case. Optional; it works beside the springs.
- **Left edge:** a connector for a serial adapter (J8, JST PH with 2 mm pitch: GND, TX, RX, 5V from front to back).

The S3 does Wi-Fi, USB, audio, touch, knob, display, light sensor and the power light. The ESP32 does Bluetooth and the small jobs: the other lights,
plug detection of both jacks, what the charger can deliver (voltage on CC1 and CC2), the 5 V rail and the microphone.

| File | What |
| --- | --- |
| [preview/schematic.pdf](preview/schematic.pdf) | Circuit |
| [preview/assembly.pdf](preview/assembly.pdf) | Where every part goes: part numbers on page 1, values on page 2; blue = by hand |
| [preview/bom.csv](preview/bom.csv) | All parts with LCSC numbers |
| [preview/jlcpcb/](preview/jlcpcb) | The three files to upload to JLCPCB |
| [preview/board.step](preview/board.step) | 3D model for the case |
| `aria-s3.kicad_*` | KiCad files, **generated**: change `design.py`, run `./build.sh` |

## Before ordering

Each of these would mean a new board if it failed:

1. **Line-in:** works (2026-12-25, module on an S3-PRO, `linein.c`): PCM1808 on the same clocks as the DAC, with the master clock from GPIO 18.
   Still to measure: its noise while Wi-Fi is busy, and with music, since the S3 divides that clock from 160 MHz, unevenly (jitter of up to 6.25 ns).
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

- **Order the audio chip first.** U4 (PCM5102APW, C1520792) was not in stock there on 2026-12-24: pre-order it for your parts library (about $2.70 each),
  and order the boards once it has arrived. Parts bought this way can only be used for assembly there. The PCM5100A (C131154) is in stock and fits, with more noise:
  see `FACTORY_PART` in `design.py`. To solder U4 yourself, add it to `FACTORY_SKIP`.
- **Tick J1 and U9** in the parts list: they are left out at first, because they need special handling.
- **Check the preview.** Compare every chip's pin 1 with the red dots in `assembly.pdf` and turn what is wrong. The rotations
  in `cpl.csv` come from public lists and are not proven for U3, U5 to U9 and any LED or diode. J1 must
  face the back edge; if fitted, U8 the left edge, and U9 with its hole towards the back.
- Every type of part that is neither "basic" nor "preferred" costs about $3 once per order (8 types here), so several boards at once are much
  cheaper each: estimated on 2026-12-23 at about $74 for 5 with the audio chip, without the bare boards ($8), shipping and taxes. The light sensor and the
  microphone are about $16 of it: to leave them off, add `U8` and `U9` to `FACTORY_SKIP` in `design.py`.
- Do not have the board washed: U9 is a microphone with an open hole.

By hand: U1 and U2 (Economic does not take the modules), J6 and J7 (PJ-324M), six springs,
F1, SW1 and SW2 (only to save their fees; take them out of `FACTORY_SKIP` in `design.py` otherwise), DS1 (the usual 0.91 inch SSD1306 module with 4 pins, printed "JMD0.91A", or HS91L02W2C01),
J8 (JST PH, 4 pins, right-angle, through-hole: S4B-PH-K). J9 stays empty without a knob.

## Soldering

1. **U4 first** if it was not fitted, while there is room: flux, one corner pin, check that all pins sit on their pads, then the rest; remove bridges with braid.
2. **U1 and U2:** a thin layer of paste on the pads and a little on the ground pad, then hot air from above, better with heat from below. Keep the hot air off
   the lights and the USB socket (kapton tape).
3. Before connecting power, measure to GND: 5 V (F1, right end), 3.3 V (test pad 3V3) and 3.3 V audio (C5) must not be shorted.
4. Power up from a supply with a current limit, 5 V at 200 mA: 3.3 V at the test pad 3V3, 3.3 V at C5.
5. Flash and test, then the jacks, J8 and the springs. (F1, SW1 and SW2 come before step 3: without F1 the board has no power.)
6. **Display last:** its pins come out of its back. Push it in until the plastic strip touches the board, GND towards the back edge, solder
   the pins from below and trim them.

**First flash:** hold BOOT, tap RESET, flash over USB-C. After that USB-C is the speaker's USB audio, so later use
the web update, BOOT + RESET again, or a serial adapter on J8 with **3.3 V signals** (5 V ones can destroy the S3). J8 names the board's own
pins, so TX goes to the adapter's RX. Its 5 V pin can power the board, through D1 and the fuse: enough for logs and flashing, and safe with USB-C plugged in as well. The S3 programs
the ESP32 itself, even a blank one: it has the ESP32's UART0, EN and GPIO 0.

## Knob (optional)

An EC11 rotary encoder with push switch, held by its nut in the case, on short wires (up to about 10 cm, away from the antennas) to J9:

| EC11 | J9 |
| --- | --- |
| Side with three pins: the outer two | A, B (swap them if it turns the wrong way) |
| Side with three pins: the middle one | GND |
| Side with two pins | PUSH and GND |

The pull-ups (10 kΩ) and filters (10 nF) are on the board. Encoder modules such as the KY-040 have pull-ups of their own: leave their + pin open.

**Firmware for this board must not drive GPIO 41 and 42:** the S3-PRO has its status LEDs there, and a closed knob contact would short the pin to ground.
Until the firmware knows the board, set `ARIA_LED_WIFI_GPIO` and `ARIA_LED_PLAY_GPIO` to -1 in `idf.py menuconfig`.

## Pins

| ESP32 GPIO | Job |
| --- | --- |
| 26, 25, 23, 22; 1, 3, 0, EN | Audio link; control link and flashing by the S3 |
| 14, 13 | Microphone clock and data (PDM). It needs I2S0, so the audio link must use I2S1 |
| 33, 32 | Plug in line-in, line-out (pull-up on; low = no plug) |
| 36, 39 | CC1, CC2: the higher one tells the charger's limit: about 0.4 V 0.5 A, 0.9 V 1.5 A, 1.7 V 3 A |
| 34 | 5 V rail × 0.353 |
| 4, 21 | Lights beside line-in and line-out |
| 27, 2, 16, 17, 18, 19 | Indicator lights: microphone, Wi-Fi, Bluetooth, USB, line-in, group. GPIO 2 must be low while the ESP32 starts for flashing: the light to ground keeps it so |

S3: as in `docs/wiring.md`, but 3 and 14 are touch springs, 40, 41 and 42 the knob (A, B, push; low when closed), and 17 is the power light instead of the RGB light: on when high
like the others, so dark until the firmware fades it in. Free: none but the strapping pins 45 and 46. ESP32, free: 35, input only (and the strapping pins 5, 12, 15).

## Against noise

- Layer 2 is a ground plane without a single track; layer 3 is 3.3 V; ground fills the rest of the outer layers.
- Power converter and USB are on the left, DAC and ADC on the right with their own quiet regulator behind a bead.
- The DAC's charge-pump capacitors sit right at its pins, away from the outputs.
- The ESP32 has its own bead and capacitors, so its transmit bursts do not reach the audio supply directly.
- 10 Ω and 54 µF in front of the ADC take ripple out of its 5 V.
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

## For the case

(0, 0) is a front corner of the board, y runs towards the back. Seen from the top with the back edge towards you, x runs to the right; **for somebody in front of the
device, x runs from right to left**, so (0, 0) is the right front corner.

| What | Where |
| --- | --- |
| M3 holes | (7.2, 7.5), (63.8, 7.5), (4, 70.5), (67, 70.5). Nylon screws at the front: they are about 10 mm from the antennas. A post below the middle helps against pressing |
| Cut-outs | y = 14.3 to 38.4, 6.5 mm deep on both sides; corners rounded by 1.5 mm; the antennas end 0.4 mm inside the edge |
| USB-C | x = 14.6; its mouth is 1.45 mm past the back edge, level with the outside of a 1.5 mm wall |
| Power light, lights beside the jacks | x = 6.8; 35.5 and 64.2; about 1.6 mm inside the back edge, shining upwards: a hole in the back wall just above the board, better with a piece of clear filament |
| Debug connector J8 | left edge, y = 55.4 to 65.6, up to 4.8 mm above the board, its mouth level with the edge: a slot in the left wall. Its pins stand out about 2 mm below the board |
| RESET, BOOT | x = 23.55, 30.4; 0.5 mm past the back edge, about 1 mm above the board: small holes, so that nobody presses them by accident |
| Line-in, line-out | x = 43.7, 56.0; thread 3.6 mm past the back edge, so that the nut holds the board to a wall of 1.5 mm |
| Knob holes J9 | x = 24.5, y = 49.4 to 57.0: GND, A, B, PUSH from front to back, 2.54 mm apart, 1 mm holes. The knob itself can go anywhere in the case |
| Touch springs | row: x = 19, 30, 41, 52 at y = 41.5; up (35.5, 31.7), down (35.5, 51.3) |
| Display | visible area 22.4 × 5.6 mm, centre (35.5, 10.1); module from x = 16.7 to 54.7 and y = 4.9 to 16.9, top about 5 mm above the board. In the case's front instead: window 23.5 × 6.5 mm, the module is 38 × 12 mm; between x = 31 and 70 nothing is in its way |
| Light sensor | left side, y = 4.6 to 11.4, centre 8.0 and about 2 mm above the board: a slit in the side wall, away from the glow of the display and the indicator lights |
| Microphone | hole at (69.0, 7.9), open to the underside: a 1.5 mm hole in the bottom of the case, sealed to the board with a ring of soft foam, and feet of 2 mm |
| Indicator lights | x = 26.8, 22.8, 18.8, 14.8, 10.8, 6.8 (microphone to group); 1.65 mm inside the front edge, shining upwards: small holes or thin spots in the lid, with thin walls between them and towards the display and the light sensor; keep the front screw posts slim |

- The jacks are the tallest parts, about 6 mm above the board.
- No metal, metallic paint, metallic tint film or carbon-fibre filament around the antennas and the springs.
