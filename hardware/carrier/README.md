# Aria carrier board, revision A

A 74.5 × 76.5 mm two-layer board that the ready-made modules plug into. Hand-soldered,
through-hole only. **Not built yet: check it against the real modules first** (below).

![Top view](preview/top.png)

- **Back edge:** the S3-PRO's USB ports, line-out, line-in.
- **Right edge:** JST connectors for touch, LED, OLED and light sensor.
- **Antennas:** at the front, about 60 mm apart and at right angles; the ESP32's reaches 6 mm
  over the edge. No copper under either. Keep metal and cables about 15 mm away from them.

## Parts

| Qty | Part | Notes |
| --- | --- | --- |
| 1 | Edgehax S3-PRO (ESP32-S3 N16R8) | USB to the back |
| 1 | ESP32 30-pin devkit, CP2102, USB-C | Bluetooth; leave it out for a speaker that only plays |
| 1 | PCM1808 module, 34 × 27 mm, purple | Line-in; leave it out if not needed |
| 1 | GY-PCM5102 module | Its own jack stays inside, unused |
| 2 | PJ-320A jack, 3.5 mm, through-hole | The surface-mount PJ-320D does not fit |
| 3, 1, 1 | JST PH 2.0 mm right angle, through-hole (S4B-PH-K, S3B-PH-K, S2B-PH-K) | |
| 3 | Female header strip, 1 × 40, 2.54 mm | Cut to 2 × 22, 2 × 15, 6 + 9 and 6 + 6 + 3 |
| 1 | 47 kΩ resistor | Optional: no pop from the DAC at power-on |
| 4 | M3 screws and spacers | Plastic ones next to the antennas |

## Before ordering

Print [preview/print-1to1.pdf](preview/print-1to1.pdf) at 100 %, check the 100 mm line and lay
the modules on it:

1. **S3-PRO:** distance between its pin rows (there are holes for 25.4 and 22.86 mm), the
   pin order printed on it, and that its USB ports end at the back edge.
2. **ESP32:** distance between its rows (holes for both) and the pin order.
3. **PCM1808 and PCM5102:** every pin on its hole.
4. **JST connectors:** 2.0 mm pitch, pins fit, opening to the outside.

Sizes come from the shops' photos and from drawings, not from measuring real parts. They are
all in `design.py` (marked MEASURE); after a change, run `./build.sh` again.

## Building

- Solder the jacks, JST connectors and resistor first, then the female headers with the
  modules plugged in, so that they line up. Use the row of holes that fits; the other stays empty.
- PCM5102 module: close the SCK bridge on its front, set H1, H2 and H4 to L and **remove the
  H3 bridge** (see `docs/wiring.md`). It needs pins on both of its rows.
- Flash the ESP32 once through its own USB **before** plugging it in, and never have both
  USB cables connected: both feed the 5 V line.
- Line-in clips above about 1 V RMS. Turn down louder sources (TV, CD player).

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
| `preview/` | Pictures, schematic and print template |

Changes made in KiCad are lost when `generate.py` runs again.
