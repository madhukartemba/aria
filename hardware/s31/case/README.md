# Case for the S31 board

65.8 × 65.8 × 14.6 mm without the feet, two printed parts, small white inserts for the lights and a dust plug. **The whole case is not printed yet,** only test pieces: the display and the optical cable fitted. The rest is calculated only.

![The case from four sides](case.png)

- The top is a cup with the lid, all four walls and ribs inside; the base is a plate that sits inside its rim, held by four screws from below.
- The display lies against the front wall, which is only 0.8 mm thick there, so that its lit area shows with about 1.2 mm of black glass around it. It is **upside down**, wires at the right: that puts its picture 0.5 mm below the middle of the front, nearly level with the lights. The firmware for this board turns the picture by itself ("Turn the display round" in Aria's settings). The light sensor looks out of the left side, the microphone out of the base.
- The board has 0.3 mm of air at the sides and the back. The socket holes are closed all round, so the board goes in tilted, sockets first.
- The opening between USB-C and line-in is the socket for an optical cable (TOSLINK, square plug, JEITA RC-5720C). It is flush with the back; a guide inside, hanging from the lid and closed towards the board, holds the plug. A slot at its end sets the red LED's place, and the plug's tip ends 0.1 mm before the LED. **An experiment:** how firmly the plug sits depends on the printer. If it is too tight or too loose, change "Width of the opening for the optical cable" (6.2 mm). A dust plug closes the opening while no cable is plugged in, and keeps the red light in.
- The lid is 1.8 mm thick, but only 1 mm above the touch springs: calculated, a finger adds about 1.9 times the signal that it would through 1.8 mm. The spots are not marked.
- The white pills of the lights are 3.8 × 2.2 mm, with 0.2 mm of air around them. Their edge is bevelled, so that they find their holes, and a drop of glue in a notch holds them.
- Every light has black walls of its own down to just above the board, so little of it reaches the next window, the display or the sockets. Some gap has to stay, since the board is tilted in.
- The four rubber feet stand in the corners. Two of them lie partly on a screw; the screw heads sit 0.2 mm below the surface, so no foot tilts.

## Print

| File | What | Color |
| --- | --- | --- |
| [black.3mf](black.3mf) | Top, base, six clips that hold the springs, dust plug | black PETG |
| [top.stl](top.stl) | Only the top, the same as in `black.3mf`, for print services that want STL (millimetres) | black PETG |
| [test.3mf](test.3mf) | Print this first: the rear right part of the top, one clip, the dust plug | black PETG |
| [white.3mf](white.3mf) | Three inserts for the front lights and a thin one for the power light at the back, all twice: a snug set and one with 0.3 mm of air | white PETG |

Sliced for an Ender-3 with a 0.4 mm nozzle, PETG at 245 °C, bed at 85 °C, layers of 0.2 mm, up to 100 mm/s:

| File | What | Time |
| --- | --- | --- |
| [AriaTop_Ender3_PETG.gcode](AriaTop_Ender3_PETG.gcode) | Top, with supports in the display window only | 2 h 37 min |
| [AriaBase_Ender3_PETG.gcode](AriaBase_Ender3_PETG.gcode) | Base | 47 min |
| [AriaClipsPlug_Ender3_PETG.gcode](AriaClipsPlug_Ender3_PETG.gcode) | Six clips, dust plug | 8 min |
| [AriaLightsWhite_Ender3_PETG.gcode](AriaLightsWhite_Ender3_PETG.gcode) | White inserts: the snug set in the front row, the looser one behind it | 4 min |

After a change in `source/` they have to be sliced again.

Walls and infill are in the files. Use PETG, not PLA: PLA goes soft at 55 to 60 °C, and the inside may get that warm in a hot room.

Nothing needs supports, the white inserts neither. The top lies on its lid, and the lower edge of the display window is a bridge of 25 mm: if your printer sags there, paint supports into the window only.

The display's place and the lights are in the [test print for both cases](../../s3-modules/case/README.md#tests). Try in the test piece whether an audio plug, a USB-C plug, the optical cable, the LED and a washer with its clip fit. Then print the top and try a board in it: a printer that is off by more than 0.2 mm may make it too tight at the sides; sand it a little then.

## Also needed

- 4 countersunk screws M3 × 12 (ISO 10642), which cut their own thread
- 6 springs, 5 mm wide, 8 mm long, soft (about 0.4 N when pressed 1.5 mm), and 6 flat M3 washers (7 mm wide, 0.5 mm thick)
- 4 stick-on rubber feet, 8 × 2 mm
- The 0.91" display on four short wires. The recess is for a board of 38 × 12 mm: measure yours first
- A ring of soft foam, 5 mm wide with a 2.5 mm hole, for the microphone's tube

## Put it together

0. For the optical output, bend both legs of the red LED down right behind its rim and push them loosely through the board, the shorter one into the square hole. Don't solder it yet; tape holds it.
1. Lay the top on its lid. Push the white inserts in from inside, held with tweezers by their two notches: the three thicker ones at the front, the thin one at the back. Try the snug set first (3.8 mm wide); if one does not go in without force, take the looser set (3.6 mm). Each must sit against the wall, then a tiny drop of glue into a notch holds it. Let it dry before you turn the top over.
2. In each of the six round slots: a washer, a clip on it, a spring in the clip. Turn the clips' openings towards the audio sockets.
3. Set the display in its recess, wires at the right (seen from the front), the edge nearer the lid first. Its wires stay on.
4. Tilt the board in, parts side down and sockets first, then lay the front edge down. The LED slides into its slot; take its tape off before the front goes down. Don't force it: calculated, there are 0.2 to 0.4 mm to spare, depending on the height of the audio sockets.
5. The LED's legs now stick out of the board's underside. Push the LED into the slot as far as it goes and towards the sockets until its rim stops, solder it, and cut the legs to 2 mm at most.
6. Stick the foam ring on the tube inside the base, set the base in, and drive the screws in slowly by hand.
7. Push the dust plug in. It is a solid block, held by two small ribs that the first push presses flat; a fingernail under its left or right edge pulls it out. Too loose or too tight: `grip` in `source/dust_plug.part`.
8. Stick the feet onto the shallow marks in the corners, last of all: two of them have to come off to open the case.

## Checked by calculation

| Load | Result |
| --- | --- |
| Thumb (50 N) on the lid | bends 0.26 mm; would take 2.7 times the load |
| Thumb (50 N) above the display | bends 0.18 mm; 2.3 times. Just within the limits of 0.2 mm and 2 times |
| 75 N above the display | bends 0.27 mm; 1.46 times. **Misses the limits** of 0.2 mm and 2 times; the display has 0.3 mm of play in height, so the glass should just not be squeezed |

Calculated for the worst case: the front right screw, halfway between two feet, and most of the board and base carry nothing.

Not checked: how much light still gets through, how firmly the dust plug holds, a fall, and what the walls do to the antenna. Compare the Wi-Fi signal with and without the lid on the first board.

`source/` has the shapes in the text format of Claude's 3D Builds, where the case was designed; change them there, then export the three print files again.
