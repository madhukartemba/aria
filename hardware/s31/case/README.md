# Case for the S31 board

65.8 × 65.8 × 14.6 mm without the feet, two printed parts and small white inserts for the lights. **Not printed yet:** fit and strength are calculated only.

![The case from four sides](case.png)

- The top is a cup with the lid, all four walls and ribs inside; the base is a plate that sits inside its rim, held by four screws from below.
- The display stands behind the front wall, so that only its lit area shows. The light sensor looks out of the left side, the microphone out of the base.
- The board has 0.3 mm of air at the sides and the back. The socket holes are closed all round, so the board goes in tilted, sockets first.
- The lid is 1.8 mm thick, because the touch springs work through it. Their spots are not marked.
- The rubber feet mirror each other. They are not right in the corners, where two of the screws are.

## Print

| File | What | Color |
| --- | --- | --- |
| [black.3mf](black.3mf) | Top, base, six clips that hold the springs | black PETG, about 32 g with the inserts |
| [white.3mf](white.3mf) | Three inserts for the front lights, three for the back | white PETG |

Walls and infill are in the files. Print the top first and try a board in it: a printer that is off by more than 0.2 mm may make it too tight at the sides; sand it a little then.

## Also needed

- 4 countersunk screws M3 × 12 (ISO 10642), which cut their own thread
- 6 springs, 5 mm wide, 8 mm long, soft (about 0.4 N when pressed 1.5 mm), and 6 flat M3 washers (7 mm wide, 0.5 mm thick)
- 5 stick-on rubber feet, 8 × 2 mm
- The 0.91" display on four short wires. The recess is for a board of 38 × 12 mm: measure yours first
- A ring of soft foam, 5 mm wide with a 2.5 mm hole, for the microphone's tube

## Put it together

1. Lay the top on its lid. Push the white inserts in from inside: the three with feet at the front, the flat ones at the back.
2. In each of the six round slots: a washer, a clip on it, a spring in the clip. Turn the clips' openings towards the audio sockets.
3. Set the display in its recess, upper edge first. Its wires stay on.
4. Tilt the board in, parts side down and sockets first, then lay the front edge down. Don't force it.
5. Stick the foam ring on the tube inside the base, set the base in, and drive the screws in slowly by hand.
6. Stick the feet on. The middle one sits deeper on purpose: it only touches the table when somebody presses hard on the lid.

## Checked by calculation

| Load | Result |
| --- | --- |
| Thumb (50 N) on the lid | bends 0.21 mm; would take 2.9 times the load |
| Thumb (50 N) above the display | bends 0.13 mm; 3.6 times |
| 75 N above the display | bends 0.20 mm, just at the limit set for the glass; 2.4 times |

Not checked: a fall, and what the walls do to the antenna. Compare the Wi-Fi signal with and without the lid on the first board.

`source/` has the shapes in the text format of Claude's 3D Builds, where the case was designed; change them there, then export both files again.
