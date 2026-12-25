# Case for the S31 board

65.8 × 65.8 × 14.6 mm without the feet, two printed parts and small white inserts for the lights. **Not printed yet:** fit and strength are calculated only.

![The case from four sides](case.png)

- The top is a cup with the lid, all four walls and ribs inside; the base is a plate that sits inside its rim, held by four screws from below.
- The display stands behind the front wall, so that only its lit area shows. The light sensor looks out of the left side, the microphone out of the base.
- The board has 0.3 mm of air at the sides and the back. The socket holes are closed all round, so the board goes in tilted, sockets first.
- The opening between USB-C and line-in is the socket for an optical cable (TOSLINK, square plug, JEITA RC-5720C). It is flush with the back; a guide inside, hanging from the lid, holds the plug. The plug's tip ends 0.1 mm before the red LED on the board. **An experiment:** how firmly the plug sits depends on the printer. If it is too tight or too loose, change "Width of the opening for the optical cable" (6.2 mm). Light and dust get in while no cable is plugged in.
- The lid is 1.8 mm thick, because the touch springs work through it. Their spots are not marked.
- The four rubber feet stand in the corners. Two of them lie partly on a screw; the screw heads sit 0.2 mm below the surface, so no foot tilts.

## Print

| File | What | Color |
| --- | --- | --- |
| [black.3mf](black.3mf) | Top, base, six clips that hold the springs | black PETG, about 32 g with the inserts |
| [white.3mf](white.3mf) | Three inserts for the front lights, one for the power light at the back | white PETG |

Walls and infill are in the files. Print the top first and try a board in it: a printer that is off by more than 0.2 mm may make it too tight at the sides; sand it a little then.

## Also needed

- 4 countersunk screws M3 × 12 (ISO 10642), which cut their own thread
- 6 springs, 5 mm wide, 8 mm long, soft (about 0.4 N when pressed 1.5 mm), and 6 flat M3 washers (7 mm wide, 0.5 mm thick)
- 4 stick-on rubber feet, 8 × 2 mm
- The 0.91" display on four short wires. The recess is for a board of 38 × 12 mm: measure yours first
- A ring of soft foam, 5 mm wide with a 2.5 mm hole, for the microphone's tube

## Put it together

0. For the optical output, solder the red LED lying on a 1.6 mm scrap of circuit board, its tip 7.8 mm from the rear edge. The shorter leg goes into the square hole.
1. Lay the top on its lid. Push the white inserts in from inside: the three with feet at the front, the flat one at the back.
2. In each of the six round slots: a washer, a clip on it, a spring in the clip. Turn the clips' openings towards the audio sockets.
3. Set the display in its recess, upper edge first. Its wires stay on.
4. Tilt the board in, parts side down and sockets first, then lay the front edge down. Don't force it: calculated, there are 0.2 mm to spare, and an LED that sits too high or too far back takes them away.
5. Stick the foam ring on the tube inside the base, set the base in, and drive the screws in slowly by hand.
6. Stick the feet onto the shallow marks in the corners, last of all: two of them have to come off to open the case.

## Checked by calculation

| Load | Result |
| --- | --- |
| Thumb (50 N) on the lid | bends 0.26 mm; would take 2.7 times the load |
| Thumb (50 N) above the display | bends 0.20 mm; 2.8 times |
| 75 N above the display | bends 0.30 mm; 1.8 times. **Misses the limits** of 0.2 mm and 2 times; the display has 0.4 mm of play in height, so the glass should not be squeezed |

Calculated for the worst case: the front right screw, halfway between two feet, and most of the board and base carry nothing.

Not checked: a fall, and what the walls do to the antenna. Compare the Wi-Fi signal with and without the lid on the first board.

`source/` has the shapes in the text format of Claude's 3D Builds, where the case was designed; change them there, then export both files again.
