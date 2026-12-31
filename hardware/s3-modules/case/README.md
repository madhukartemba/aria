# Case for the board with the S3-PRO and modules

102.6 × 91.8 × 19.7 mm without the feet: a top (lid and walls in one piece) and a base, held by three tabs at the front and two screws at the back, two small white parts for the lights and a dust plug.
**The whole case is not printed yet,** only test pieces: the display, the USB ports and the optical cable fitted. The rest of the fits, light and strength are calculated only, with the sizes of some modules taken from photos.

![The case from the front and from behind, the board on its base, and the top from inside](case.png)

- **All modules are soldered straight in** with their pin headers. There is no room for sockets.
- **Front:** the display on the left, three small lights on the right, level with it and as far from the right end as the display's window is from the left one (15.6 mm): a piece of NeoPixel strip behind a white comb. The display stands **upside down**, which puts its lit area 1.3 mm above the middle of the front, as low as it can go: it stands on the circuit board's edge. The firmware for this board turns the picture by itself ("Turn the display round" in Aria's settings).
  The front wall is only 0.8 mm thick around the display, so its glass sits close to the outside.
- **Right side:** a 5 × 2 mm opening for the light sensor. The sensor looks up, so a white slope above it catches the light from the side.
- **Back,** seen from behind, left to right: line-out, line-in, optical output, two holes for the USB-C ports in a shallow field. One plug's grip may be up to 12.3 × 6.5 mm; for both at once, 11 mm wide at most.
- **Optical output:** the opening holds the usual square plug (TOSLINK), with the same shape as in the case for the S31 board, and a guide sets the red LED's place. How firmly the plug sits depends on the printer: change `optical_width`.
- **Touch:** the TTP224 board is taped under the lid, which is 1.6 mm thick there. Nothing marks the spot from outside.
- **Front lights:** three pixels of a WS2812B strip with 144 per metre, 10 mm wide, bare (IP30; one in a silicone sleeve is too thick). It stands on its long edge in a slot of the top behind the front wall, 20.8 mm long, where a springy finger clicks below its right corner and holds it. The slot takes up to 2.3 mm:
  1.6 for the pixels, the rest for the strip, its sticky back and the paper on it. Black ribs stand between the pixels. The white comb in front of them is one piece; its pills are 4.6 × 2.4 mm, with 0.2 mm of air and a bevelled edge.
- **Lettering and logo** take about the same share of the case as on the S31's: ARIA 49 % of the width, 26 % free on each side and 18 % in front, all letters equally high. Inside, the lid is 0.6 mm thicker below it. Its grooves are drawn bolder than they should look (2 mm wide, 1.4 on the S31), since the squashed first layer narrows them.
- **Black walls** stand round the front lights, the light sensor, the red LED and the USB ports, down to 0.3 or 0.4 mm above the board. Lights on the S3-PRO may still show faintly round the USB ports.
- Every fit has about 0.3 mm of air, for a printer that is off by up to 0.25 mm (`air` in `source/top.part`). The dust plug is a solid block; two small ribs hold it by friction, and the first push presses them flat.
- Plastic only, no metallic or carbon filament: both radios are inside.

## Measure first

Change these in `source/` if yours differ, then export the files again. Heights are from the board's top to the part, with the module's plastic pin strip lying on the board.

| What | Assumed | Setting |
| --- | --- | --- |
| Highest part: the PCM1808 module's capacitors | 11.8 mm; there is 1 mm of air above | `tallest` in `top.part` |
| Middle of both USB-C ports | 5.7 mm, their ends level with the board's edge | `usb_z`, `usb_end` in `top.part` |
| Display board | 38 × 12 mm | `display.part` |
| Display's lit area, off the middle of its board | 0.8 mm | `screen_up` in `top.part` |
| Touch board | 35 × 29 mm | `touch.part` |

## Print

| File | What | Color |
| --- | --- | --- |
| [tests/all-tests.3mf](tests/all-tests.3mf) | All fits of both cases, see below: 16 small pieces | black PETG |
| [tests/second-tests.3mf](tests/second-tests.3mf) | Only what changed after the first test print: display, lights and dust plugs, 13 small pieces, about 8 g | black PETG |
| [top.3mf](top.3mf) | Lid and walls, lying on the lid | black PETG |
| [base.3mf](base.3mf) | Base | black PETG |
| [dust_plug.3mf](dust_plug.3mf) | Closes the optical output while no cable is in | black PETG |
| [white.3mf](white.3mf) | The comb of the front lights, twice: a snug one and one with 0.3 mm of air; the slope that leads light to the light sensor | white PETG |

Sliced for an Ender-3 with a 0.4 mm nozzle, PETG at 245 °C, bed at 85 °C, layers of 0.2 mm, up to 100 mm/s:

| File | What | Time |
| --- | --- | --- |
| [AriaS3Top_Ender3_PETG.gcode](AriaS3Top_Ender3_PETG.gcode) | Top, with supports in the display window only | 4 h 10 min |
| [AriaS3BasePlug_Ender3_PETG.gcode](AriaS3BasePlug_Ender3_PETG.gcode) | Base, and the dust plug behind it | 1 h 32 min |
| [AriaS3LightsWhite_Ender3_PETG.gcode](AriaS3LightsWhite_Ender3_PETG.gcode) | White parts: the snug comb in front, the looser one behind it, then the slope | 11 min |

After a change in `source/` they have to be sliced again.

0.2 mm layers, no supports; walls and infill are in the files. If your printer sags in the display window, a bridge of 24 mm, paint supports there only. Not PLA: it goes soft at 55 to 60 °C.

### Tests

One print with the fits that calculation cannot judge, for this case and for the [S31 board's](../../s31/case/README.md) (the same pieces as in its `test.3mf`). It is 218 mm wide; on a smaller bed let the slicer arrange the pieces.

| Piece | Try | Good | Otherwise change |
| --- | --- | --- | --- |
| S3 back wall | The S3-PRO's ports from inside, one and two USB-C plugs from outside | Ports do not touch, plugs go in fully | `usb_width`, `usb_height`, `usb_z` |
| | PJ-324M jack | Slides through freely | `jack_hole` |
| | Optical cable | Goes in by hand, clicks, holds | `optical_width` |
| | Dust plugs marked S3 and S3+ (tighter) | Goes in with a firm push, stays, comes out with a fingernail under its left or right edge | `grip` in `dust_plug.part`: 0.1 mm is S3, 0.2 mm is S3+ |
| | Red LED in the slot behind the optical opening | Slides in, does not wobble sideways | `led_slot` |
| | M3 × 12 through the screw seat into the pillar | Cuts its thread by hand, holds | `boss_hole`: larger if the pillar cracks, smaller if it strips |
| S3 front corner (from before the three front lights: the light insert and its hood are gone) | Base tab into its slot; light insert from above, open side to the inside, then forward; white LED in its hood | All without force, little play | `air`, which changes nearly every fit |
| S31 back wall | Audio plug, USB-C plug, optical cable, dust plug (unmarked, or S31 and S31+ in the second print), red LED, M3 screw, spring clip with washer | As above | `cup.part`, `dust_plug.part`, `spring_clip.part` of that case. Its fits are tighter, from before the 0.3 mm |
| S31 front lights, S31 back light | White inserts, pushed in from inside | Slide in without force, end level with the outside | `fit` in `front_insert.part`, `back_insert.part` of that case. The inserts in these test prints are from before: `white.3mf` of that case has the present ones, snug and loose |
| Display | See below | | |

**Display:** the flat piece has the display's window and place from the S31 board's case (left half) and from this one (right half). Lay the display in from behind, glass against the front and its wires at the right, seen from the front, stand the piece upright, light the whole display and look straight at it.

| Black border | S31 | This case |
| --- | --- | --- |
| Left and right | 1.3 mm | 1.3 mm |
| Top | 1.2 mm | 1.3 mm |
| Bottom | 1.2 mm | 1.1 mm |

The display can move 0.3 mm sideways. Should top and bottom be off, change `screen_up` by half of the difference (lower if the top is too thick), here in `top.part`, for the S31 board in `cup.part`.

The pieces cannot show how the whole board tilts in, the lid's strength, light that leaks, or whether the window's lower edge, a bridge of 25 mm in the real case, sags.

## Also needed

- 2 countersunk screws M3 × 12 (ISO 10642), which cut their own thread
- 4 stick-on rubber feet, 8 × 2 mm
- Thin double-sided tape for the touch board, three drops of super glue for the white slope and the comb
- 3 pixels of a NeoPixel strip (above) and three thin wires, about 10 cm each, 28 or 30 AWG

## Put it together

1. Solder everything but the red LED ([../README.md](../README.md#building)) and try the board outside the case. Bend both of the red LED's legs down right behind its rim and push them loosely through the board, the shorter one into the square hole. Tape holds it for now.
   Wire up the strip as in [the board's README](../README.md#front-lights).
2. Lay the top on its lid. Take the white comb with tweezers by its two notches, pills towards the front, the long bar away from the lid. Lower it in behind the front wall, then push it forward until its pills are level with the outside. Try the snug one first (pills 2.4 mm high); if it does not go in without force, take the other (2.2 mm). A tiny drop of glue in a notch holds it; let it dry.
   Slide the strip in behind it, pixels towards the front, wires at the left as seen from the front, until it stops at the lid and the small finger at its right end clicks below its corner. Leave the paper on its sticky back. To take it out, bend the finger to the right a little: it is 1 mm thin. Glue the white slope into the black frame beside the side opening, its open side towards the opening.
3. Tape the touch board into its recess, pads towards the lid, wires towards the front.
4. Slide the display into its rails, glass towards the window, the lit area farther from the lid. Its wires are then at the right, seen from the front.
5. Plug the cables in while the board stands beside the top: they need about 10 cm. Fold them and the strip's wires into the space in front of the ESP32, clear of the black walls.
6. Tilt the board in by about 15°, parts down, jacks and USB first. Take the LED's tape off, then lay the front edge down. It should go in without force.
7. Push the red LED into its slot and back until its rim stops, solder it, and cut the legs to 2 mm.
8. Hook the base's three tabs into the front wall, lay the back down, and drive the two screws in slowly by hand.
9. Stick the feet into the round marks and push the dust plug in.

## Checked by calculation

| What | Result |
| --- | --- |
| Way in | the board tilted in, in small steps: at least 0.26 mm to spare up to 12°, from half a degree on; the slot of the front lights is never the tightest spot (0.34 mm to the light sensor's module) |
| Thumb (50 N) on the middle of the lid | would take 1.93 times the load, just below the target of 2: the large lettering costs a little, which was accepted. A poor print could crack earlier |
| The same above the capacitors, and at the left | 2.3 and 2.7 times |
| The strip clicking into its slot | about 6 N, and 0.7 % stretch in the finger; 23 N and 0.9 % if the printer makes everything 0.1 mm too thick |
| Light for the sensor | about 29 % of what a 5 mm hole above it would let in: a dim room of 20 lux reads as 0.4. The firmware for this board makes up for it (`CONFIG_ARIA_LIGHT_SHARE`): change both together |

Not checked: a real print, how much light of the three front lights reaches the light sensor or the next pill, how firmly the dust plug holds, a fall, and what the walls do to Wi-Fi.

`source/` has the shapes in the text format of Claude's 3D Builds, where the case was designed, `tests/` those of the test pieces. Change them there, then export the files again.
