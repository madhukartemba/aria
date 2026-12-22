# Aria carrier board, revision A

A 90 × 88 mm two-layer board that the ready-made modules plug into. Hand-soldered,
through-hole only. **Not built yet: check it against the real modules first** (below).

![Top view](preview/top.png)

- **Back edge:** the S3-PRO's USB ports; line-in and line-out. Nothing sits above the jacks.
- **Front edge:** JST connectors for the front panel: LED, light sensor, OLED.
- **Back, in the middle:** JST connectors for the touch module in the lid.
- **Room:** about 2 mm between the modules, so each can be plugged in and out by itself.
- **Antennas:** about 70 mm apart and at right angles: the S3's points to the front, the
  ESP32's to the right side. No copper under or in front of either. Keep metal and cables
  about 15 mm away from them where possible.

## Parts

| Qty | Part | Notes |
| --- | --- | --- |
| 1 | Edgehax S3-PRO (ESP32-S3 N16R8) | USB to the back |
| 1 | ESP32 30-pin devkit, CP2102, USB-C | Bluetooth; leave it out for a speaker that only plays |
| 1 | PCM1808 module, 34 × 27 mm, purple | Line-in; leave it out if not needed |
| 1 | GY-PCM5102 module | Its own jack stays inside, unused |
| 2 | PJ-324M jack, 3.5 mm, 5 pins, with nut | Must have all five pins (XKB's PJ-324M0; not M1 to M3) |
| 3, 1, 1 | JST PH 2.0 mm right angle, through-hole (S4B-PH-K, S3B-PH-K, S2B-PH-K) | |
| 1 | Female header strip, 1 × 40, 2.54 mm | Cut to 2 × 15 for the ESP32; the others are soldered in with their own pins |
| 1 | R1, 47 kΩ | Optional: no pop from the DAC at power-on |
| 1, 1 | R2, 10 kΩ and R4, 1 kΩ | Plug detection of line-in; without it leave them out |
| 1 | R3, 10 kΩ | With R2, so that both channels are loaded alike |
| 4 | M3 × 6 mm screws, pan or button head | Head up to 6 mm wide, no washer |
| 4 | M3 heat-set inserts, brass, 5 mm long | For the posts in a printed case |

## Before ordering

Print [preview/print-1to1.pdf](preview/print-1to1.pdf) at 100 %, check the 100 mm line and lay
the modules on it:

1. **S3-PRO:** do its USB ports end level with the back edge? This is the least certain size.
2. **All four modules and the jacks:** does every pin land on its hole?
3. **JST connectors:** 2.0 mm pitch, pins fit.
4. **Jacks:** with a plug in, beep its tip to pin 5, ring to 2, sleeve to 1. Without a plug, 4 and 5
   are connected; with one they are not.

Where the sizes come from (all are in `design.py`; after a change, run `./build.sh` again):

| Module | Pin order | Row distance |
| --- | --- | --- |
| S3-PRO | Edgehax's pinout PDF | 25.4 mm: measured 25.8 to 26.3 in a photo of the real board |
| ESP32 30-pin | Shop's photos | 25.4 mm: measured 25.75 in a photo; five published footprints agree |
| PCM1808 | Shop's photos | 25.4 mm: measured 25.37 in a straight photo |
| PCM5102 | Photos of the real board | Open recreation of the module |
| PJ-324M | Drawings of three makers | They differ by up to 0.3 mm; the slots have room for it |

Measured in photos means a few tenths of a millimetre, enough to tell 25.4 from the other
common distance, 22.86 mm.

## Building

The S3-PRO, PCM5102 and PCM1808 are soldered in with male pins; the ESP32 goes in sockets, since
its USB port cannot be reached on the board and its firmware is still to be written. Once it has the
updater that the S3 can always start (`docs/wiring.md`, Recovery), it can be soldered in as well.
(Sockets for all of them work too: 8.5 mm more height.)

1. Try every module on wires first. Once soldered in, they are very hard to get out.
2. All pins point **down, away from the components**, with the black or yellow strip between the
   module and the board. A PCM5102 whose pins are on the component side needs them moved.
3. PCM5102: close the SCK bridge on the front, set H1, H2 and H4 to L and **remove the H3 bridge**
   (see `docs/wiring.md`). H1 to H4 are on its back: out of reach once it is soldered in. It needs
   pins on both rows, 6 and 9; the PCM1808 on all three, 6, 6 and 3.
4. Solder the resistors on the **underside** and trim their ends flush on the top, then the jacks,
   the JST connectors and the ESP32's sockets.
5. Put in one module, solder two pins at opposite corners, check that it lies flat, then the rest.
6. Trim the pins to 1 to 2 mm below the board. Wear eye protection. Touch up joints that got a jolt.
7. Before connecting power, check that 5V, 3V3 and GND are not shorted to each other.

- Flash the ESP32 once through its own USB **before** plugging it in, and never have both
  USB cables connected: both feed the 5 V line.
- Line-in clips above about 1 V RMS. Turn down louder sources (TV, CD player).

## For the case

A flat, square box with round corners. `preview/board.step` is the bare board for CAD; the
corners have a radius of 4 mm at the front and 5 mm at the back. Position (0, 0) is the front
left corner seen from the top, x to the right, y towards the back.

| What | Where |
| --- | --- |
| M3 holes (3.2 mm) | (5, 5), (85, 5), (38, 84), (71.65, 80.5): none is under a module |
| Line-in, line-out | x = 62.4 and 81.4, centre 3 mm above the board; M6 thread, 3.5 mm past the edge |
| S3-PRO USB ports | about 6 mm to either side of x = 18.1, centre about 6 mm above the board (14 mm in sockets): MEASURE |
| S3-PRO outline | x = 2.5 to 33.7 at the back edge: its square corners stand above the board's round ones |
| PCM5102's own jack | sticks out about 1 mm on the right, at y = 45 |
| Highest part | the PCM1808's capacitors and the ESP32 in its sockets, both about 15 to 17 mm above the board: MEASURE |

- **Posts:** 5 mm high or more, about 8 mm wide, for heat-set inserts (hole as their maker says,
  usually 4.0 to 4.2 mm, at least 6 mm deep). Without inserts: M3 × 10 mm self-tapping screws in
  2.5 mm holes, which wear out after some openings.
- **Support under the S3-PRO:** its back corner, under the USB ports, has no screw. Put a plain post
  or ledge of the same height there, at about (18, 84), between the two pin rows.
- Seen from behind, USB is on the left and the jacks on the right. The jacks' thread goes
  through 6.3 mm holes in the back wall, which should be no more than about 1.5 mm thick there
  so that the nut still gets a grip.
- Leave about 10 mm between the front edge and the front wall for the OLED and the JST plugs.
- Plastic only: metal or metallic paint blocks both radios. Put the OLED in the middle of the
  front or to the S3's side of it, not in front of the ESP32's antenna (right end, seen from the top).
- The touch module goes flat against the inside of the lid, up to about 2 mm thick there.

## Plug detection

With nothing plugged into line-in, the jack's switch connects S3 GPIO 3 to the left input, which
R2 holds near ground: the pin reads low against its internal pull-up. A plug opens the switch and
the pin goes high. Line-out has no detection: its switch pins are not connected.

## Connectors (pin 1 first)

| Connector | Pins |
| --- | --- |
| TOUCH A | 3V3, GND, T1, T2 |
| TOUCH B | T3, T4 |
| LED 5V | 5V, GND, DATA |
| OLED, LIGHT | 3V3, GND, SDA, SCL |

Names are printed on the underside. Ready-made JST cables do not all have the same wire
order: check with a meter before connecting a module.

## Files

| File | What |
| --- | --- |
| `design.py` | The design as data: module sizes, connections, placement |
| `generate.py` | Draws schematic, footprints and board from it, and checks that they agree |
| `route.py` | Exchange with the autorouter, ground planes and vias |
| `build.sh` | All of it, then KiCad's checks, Gerbers, schematic PDF and print template in `out/` |
| `aria-carrier.*` | The result, for KiCad 9 |
| `preview/` | Pictures, schematic, print template and the bare board as STEP |

Changes made in KiCad are lost when `generate.py` runs again.
