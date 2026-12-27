# Case for the board with the S3-PRO and modules

102.6 × 102.6 × 27 mm without the feet: a top (lid and walls in one piece) and a base, held by four screws from below. **Not printed yet:** only checked for collisions, with the heights of some modules guessed.

![The case from the front, from behind, open, and the top from inside](case.png)

- **Front:** the display on the left, on the right a 3 mm hole for the white LED, which sits on the board 6 mm behind it. Both are at half the case's height and equally far from the case's ends. A short piece of clear 3 mm rod in the hole makes it an even dot; it also works without.
- **Lid:** the lettering, and a 5 mm hole for the light sensor in the front right corner (`light_window = false` leaves it out).
- **Back,** seen from behind, left to right: line-out, line-in, optical output, one opening for both USB-C ports. Three groups with equal gaps of 13.8 mm; the optical output is level with USB, the jacks are 2.7 mm lower because they lie on the board.
- **Optical output:** the opening holds the usual square plug (TOSLINK), with the same shape as in the case for the S31 board. A guide behind it also sets the red LED's place. How firmly the plug sits depends on the printer: change `optical_width`.
- **Touch:** the TTP224 board is stuck into a shallow recess under the lid, on the left behind the display, above the S3-PRO. The lid is 1.6 mm thick there. Nothing marks the spot from outside.
- Plastic only, no metallic filament: both radios are inside.

## Measure first

These are guesses from photos. They are at the top of `case.scad`; change them, then run `./build.sh`.

| What | Assumed | Setting |
| --- | --- | --- |
| Highest part above the board: the PCM1808's capacitors, the ESP32 in its sockets | 16 and 15.8 mm; there is room for 17.5 | `headroom` |
| Both USB-C ports: middle above the board | 5.7 mm, S3-PRO soldered in with its own pins. In sockets they sit 8.5 mm higher and no longer fit the opening | `usb_z` in `parts.scad`, from `../models.py` |
| Touch board | 35 × 29 mm | `touch` |
| Display board | 38 × 12 mm | `display` |
| Light sensor: distance from its pins to the sensor's middle | 10.2 mm | `LIGHT_SENSOR` in `../design.py` |

## Print

| File | What |
| --- | --- |
| [test.3mf](test.3mf) | Print this first: the back of the top with all sockets |
| [top.3mf](top.3mf) | Lid and walls, lying on the lid |
| [base.3mf](base.3mf) | Base |
| [dust_plug.3mf](dust_plug.3mf) | Closes the optical output while no cable is in |

PETG, 4 walls, 0.2 mm layers, no supports. Not PLA: it goes soft at 55 to 60 °C. The holes in the walls are short bridges; the longest are the display window (24 mm) and the USB opening (26 mm).

Try in the test piece whether both USB plugs, an audio plug's nut, the optical cable and the LED fit.

## Also needed

- 4 countersunk screws M3 × 16 (ISO 10642), which cut their own thread
- 4 stick-on rubber feet, 8 × 2 mm
- Thin double-sided tape for the touch board
- Recommended: 13 mm of clear 5 mm acrylic rod for the light sensor. The hole is a narrow tube 13 mm deep; without a rod only a few percent of the room's light reach the sensor

## Put it together

1. Solder everything but the red LED ([../README.md](../README.md#building)). Bend both of its legs down right behind its rim and push them loosely through the board, the shorter one into the square hole. Tape holds it for now.
2. Lay the top on its lid. Stick the touch board into its recess, pads towards the lid. If it has parts on that side, it needs thicker tape around them.
3. Slide the display down into its rails, glass towards the window, the lit area nearer to the lid.
4. Plug the cables in at the front of the board while it still stands beside the top: they need about 10 cm of length. Fold them into the space in front of the ESP32.
5. Lay the board in, parts down and **5 mm towards the front**, then slide it back: the jacks go through their holes, the LED into its guide. Take the LED's tape off just before.
6. The LED's legs stick out of the board's underside. Push the LED back until its rim stops, solder it, and cut the legs to 2 mm.
7. Screw the nuts onto the jacks. Set the base in and drive the four screws in slowly by hand.
8. Stick the feet into the round marks. Push the dust plug in, and the clear rod into the lid's hole until it stops, level with the lid.

The plugs open towards the lid: to change a cable, take off the base and the jacks' nuts and lift the board out.

## Checked

`./check.sh` takes the board with simple shapes of all modules through the way in: from below, 5 mm to the front, then five steps back. It also checks the finished device, the soldered pins against the base, the display, and the touch board.
Not checked: strength, how much light the LED's guide lets out, and what the walls do to Wi-Fi.
