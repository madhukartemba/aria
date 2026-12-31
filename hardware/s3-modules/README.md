# Aria on an S3-PRO and ready-made modules, revision A

A 98 × 88 mm two-layer board that takes ready-made dev boards and modules. Hand-soldered, through-hole only, **one or two resistors**.
**Routed on 2026-12-27, not ordered or built yet.** The placement was tested the same day, before ordering ([how](#before-ordering)).

![Placement](preview/placement.png)

| Top, without the modules | Underside |
| --- | --- |
| ![Top](preview/top.png) | ![Underside](preview/bottom.png) |

The front edge is at the bottom: left and right are as seen by somebody in front of the device. A printed case for it, together 102.6 × 91.8 × 19.7 mm: [case/](case/README.md).

Three columns leave little empty space: the S3-PRO on the left, the ESP32 in the middle, the audio modules on the right. The depth comes from the S3-PRO and the free space
its antenna needs in front of it. Along the back the gaps between both jacks, the optical output and the USB ports are equal (`PORT_GAP` in `design.py`).

It follows the carrier board of 2026-12-23 (in the git history: `hardware/carrier`), with these changes:

- **Optical output:** an ordinary red LED, as tried on an S3 on 2026-12-25. The case holds the cable's plug.
- **Two resistors instead of four**, one for each LED, both 100 Ω. See [Why so few resistors](#why-so-few-resistors).
- **Touch:** a TTP224 board with four pads in a row, stuck under the lid.
- **Light sensor:** a GY-302, soldered in flat like the other modules. It sits in the front right corner; the case leads light from the side to it.
- **Front lights:** three NeoPixels on the pin that was meant for one white LED ([how](#front-lights)). The board, its lettering, schematic and pictures still show the LED (D2) and its resistor (R2).
- **The S3 can program the ESP32** through a wire to its GPIO 0.
- The plugs stand in a row at the front with nothing above them, and the cables plug in from above. No screw in front of an antenna any more.
- No microphone.

## Parts

| Qty | Part | Notes |
| --- | --- | --- |
| 1 | Edgehax S3-PRO (ESP32-S3 N16R8) | USB to the back |
| 1 | ESP32 30-pin devkit, CP2102, USB-C | Bluetooth; leave it out for a speaker without |
| 1 | PCM5102 module (GY-PCM5102) | Line-out. Its own jack stays inside, unused |
| 1 | PCM1808 module, 34 × 27 mm, purple | Line-in; leave it out if not needed |
| 2 | PJ-324M jack, 3.5 mm, 5 pins, with nut | Must have all five pins |
| 1 | Red LED, 3 mm, clear, fast (about 650 nm) | Optical output |
| 3 pixels | WS2812B strip, 144 per metre, 10 mm wide, bare (IP30) | Behind the front wall, in place of the white LED |
| 1 | R1, 100 Ω, ordinary (1/4 W) | For the red LED. R2 stays empty, see [Front lights](#front-lights) |
| 1 | 0.91" OLED, 128 × 32, SSD1306, I2C | Behind the front wall |
| 1 | TTP224 board, four pads in a row | Under the lid, outputs active high (as delivered) |
| 1 | GY-302 light sensor (BH1750), 13.9 × 18.5 mm, with its straight 5-pin header | For a display that follows the room's brightness |
| 2 and 1 | JST PH 2.0 mm, top entry (straight), through-hole: 4 pins (B4B-PH-K) and 2 pins (B2B-PH-K) | Or solder the wires straight into the holes |

## Why so few resistors

| Left out | Why that works |
| --- | --- |
| 3 for plug detection of line-in | Aria notices line-in by its sound. The jack's own switches now ground both inputs while nothing is plugged in, so the open input picks up no hum |
| 47 kΩ at the DAC's mute pin | The S3 drives the pin as soon as Aria starts. Until then it floats for a moment. Should there be a click when power comes on, solder 47 kΩ between XSMT and AGND on the DAC module |
| Pull-ups for display and light sensor | On the modules |
| Address of the light sensor | Its ADDR pin goes straight to GND: 0x23 |
| Pull-ups for the ESP32's EN and GPIO 0 | On the devkit, and inside the ESP32 |

## Pins

Same as in [docs/wiring.md](../../docs/wiring.md), except GPIO 3, 12, 14 and 17.

| Function | S3 GPIO |
| --- | --- |
| Audio: BCK, LRCK, data to the DAC, MCLK, data from the ADC | 4, 5, 6, 18, 39 |
| DAC mute (XSMT) | 48 |
| Optical output, on when high | 17 |
| Data of the front lights (NeoPixels), parallel to the S3-PRO's own white LED, which glimmers with it | 41 |
| Touch 1 to 4 | 1, 2, 7, 8 |
| Display and light sensor: SDA, SCL | 15, 16 |
| ESP32, Bluetooth link: data to it, data from it, flow control to it and from it (its GPIO 22, 23, 26, 25) | 13, 47, 21, 38 |
| ESP32, its version from TX2; to its RX2, not used | 10, 9 |
| ESP32, programming: EN, GPIO 0, to its RX0, from its TX0 | 11, 12, 14, 3 |

**Firmware:** complete since 2026-12-27, but **nothing of it has run on this board or its modules yet**. It is a build of its own (`-D ARIA_BOARD=modules`,
[README](../../README.md#build-and-flash)). The names of the ESP32's nets in the schematic (`BT_BCK`, `BT_WS`...) come from an older plan with I2S; the same wires now carry the Bluetooth radio's data
([how](../../docs/wiring.md#link-between-the-two-boards)).

## Front lights

Three pixels cut from a strip with 144 per metre, through the middle of the copper pads. They need no change of the board, only three wires of about 10 cm to the pads at the strip's **DIN** end, which is the
left one as seen from the front (the arrow on the strip points to the right):

| Strip | Goes to |
| --- | --- |
| DIN | The **left** hole of R2, seen from the front: the one farther from the light sensor. The other one goes nowhere without D2 |
| GND | The pin GND of the PCM5102 module, on its upper side, beside VIN |
| 5V | The pin VIN of the PCM5102 module, on its upper side. **Not** 3V3 |

- **Leave R2 and D2 out:** the strip stands 1.1 mm above their places. So put the DIN wire in from above, bend it to the back at once, and take one that is at most 1 mm thick with its insulation (30 AWG).
- Before the first power, check with a meter that 5V is not joined to GND or DIN. 5 V on DIN can kill the S3.
- WS2812B ask for 3.5 V on DIN when they run from 5 V, and the S3 gives 3.3. With so short a wire that usually works. If they flicker or show wrong colours, put an ordinary diode (1N4148 or 1N4007) into the 5V wire, its ring
  towards the strip: that lowers what they ask for to about 3 V.
- From left to right: network, source, Bluetooth. White means that all is well; what each colour says is at the top of [leds_pixels.c](../../firmware/main/leds_pixels.c). They are as bright as the display, 0.1 A at most.
- With a plain white LED and R2 instead, turn off `ARIA_PIXELS` in `idf.py menuconfig`. The case has no place for one any more.

## Programming the ESP32

Solder a short wire from GPIO 0 (on 30-pin boards only at the BOOT button, the side that is not GND) to the pad **IO0** at the back, between line-in and the optical output. The S3 then holds GPIO 0 low, pulses EN and talks to
the ESP32's built-in loader, which listens only on RX0 and TX0.
Aria does this by itself when Bluetooth is turned on for the first time, and after an update that brings a new program for the ESP32. Settings says so meanwhile; it takes about half a minute.

**Check this first:** the devkit's own USB chip may hold RX0 high and drown out the S3; people with other devkits report that. Power the devkit through VIN, without USB, and measure RX0 with 1 kΩ from it to GND.
If it stays near 3.3 V, the USB chip drives it: lift the small resistor between that chip's TXD and RX0, if the board has one. After that its own USB cannot program it any more.
Nothing else depends on this: the program can always go in through the devkit's own USB, **before it is soldered in**:

```bash
cd firmware/radio
idf.py build
idf.py -p /dev/ttyUSB0 flash
```

## Testing it

`firmware/test/board-modules/` is a program for the finished board, without Aria. It looks for solder bridges, tries every module and every wire to the ESP32 (which needs no program for this),
and tells on which pin something is wrong. Then it offers tests for ear, eye and finger: sound out, a loop from line-out to line-in, line-in level, optical output, lights, touch, light sensor.

1. Before the first power: no short between 5V, 3V3 and GND (meter).
2. Connect the S3-PRO's **UART** port to a computer, nothing else:

```bash
cd firmware/test/board-modules
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

3. Read the list. `FAIL` names the pin and where it goes; `look` means that a person has to decide, for example because a module is not plugged in. The front lights then blink slowly if nothing failed, fast if something did.
4. Press the letters in the menu. `c` needs a cable from LINE OUT to LINE IN.
5. Then load Aria (`idf.py -B build-modules -D ARIA_BOARD=modules -p /dev/ttyUSB0 flash`), set up Wi-Fi, turn on Bluetooth in Settings and wait half a minute.

It can also be used after a module was exchanged: it needs no Wi-Fi password and leaves Aria's settings alone.


## Before ordering

Print [preview/print-1to1.pdf](preview/print-1to1.pdf) at 100 %, check the 100 mm line and lay the modules on it:

1. **S3-PRO:** do its USB ports end level with the back edge? This is the least certain size.
2. **All four modules and the jacks:** does every pin land on its hole?
3. **Jacks:** with a plug in, beep its tip to pin 5, ring to 2, sleeve to 1. Without a plug, 4 and 5 are connected, and 2 and 3; with one they are not.
4. **Touch board, display:** which wire is which. The plugs are 3V3, GND, SDA, SCL (display), 3V3, GND, T1, T2 and T3, T4 (touch) (names are next to them and on the underside). Ready-made JST cables do not all have the same order: check with a meter.

| Module | Pin order | Row distance |
| --- | --- | --- |
| S3-PRO | Edgehax's pinout PDF | 25.4 mm: measured 25.8 to 26.3 in a photo of the real board |
| ESP32 30-pin | Shop's photos | 25.4 mm: measured 25.75 in a photo; five published footprints agree |
| PCM1808 | Shop's photos | 25.4 mm: measured 25.37 in a straight photo |
| PCM5102 | Photos of the real board | Open recreation of the module |
| GY-302 | AZ-Delivery's datasheet, seen from the sensor's side | One row, 2.54 mm. Where the sensor sits is measured in a photo: ±0.5 mm |
| PJ-324M | Drawings of three makers | They differ by up to 0.3 mm; the slots have room for it |

Measured in photos means a few tenths of a millimetre, enough to tell 25.4 from the other common distance, 22.86 mm.

## Ordering

Upload [preview/aria-modules-gerbers.zip](preview/aria-modules-gerbers.zip) to the board maker: 2 layers, 98 × 88 mm, 1.6 mm thick, any colour, no assembly. The narrowest track is 0.3 mm, the
smallest hole 0.3 mm, the smallest gap 0.2 mm, the thinnest copper ring round a hole 0.25 mm, the smallest print 1 mm high in 0.16 mm lines: within what Robu lists for two layers, and standard for other makers.

## Building

1. Try every module on wires first. Once soldered in, they are very hard to get out.
2. All pins point **down, away from the components**, with the plastic strip between the module and the board. A PCM5102 whose pins are on the component side needs them moved.
3. PCM5102: close the SCK bridge on the front, set H1, H2 and H4 to L and **remove the H3 bridge** (see `docs/wiring.md`). H1 to H4 are on its back: out of reach once it is soldered in.
4. Solder R1, the plugs, the jacks, and the GY-302 (sensor up). The ESP32 is soldered straight in like the other modules: the case has no room for sockets, and the board's lettering "in sockets" is out of date.
   Then the strip's wires ([Front lights](#front-lights)), 5V only after the PCM5102 is in. **Not the red LED yet:** the case sets its place ([case/README.md](case/README.md)).
5. Put in one module, solder two pins at opposite corners, check that it lies flat, then the rest. Trim all pins to 2 mm below the board: the case leaves 3.
6. Before connecting power, check that 5V, 3V3 and GND are not shorted to each other.

- Never connect the ESP32's own USB while the board is powered: both feed the 5 V line.
- Line-in clips above about 1 V RMS. Turn down louder sources.
- Leave the S3-PRO's microSD slot empty: its pins are used.

## Working on it

```bash
./build.sh place      # draws, checks, makes preview/placement.png; does not route
./build.sh keep       # everything with the kept routing (routing.ses); only as long as no part moves
./try.sh 1 2 3 4      # after a move: routes in several ways and compares; then copy the best .ses to routing.ses
FREEROUTING=/path/to/freerouting-cli ./build.sh      # routes once and exports
```

| File | What |
| --- | --- |
| `design.py` | The design as data: module sizes, connections, placement, checks |
| `models.py` | Simple 3D shapes of the modules, for the pictures, with the ESP32 still in sockets. The case has shapes of its own (`case/source/`) |
| `generate.py` | Draws schematic, footprints and board, and checks that they agree |
| `route.py` | Exchange with the autorouter, ground planes and vias. Keeps other tracks 0.55 mm away from the audio lines |
| `check.py` | What KiCad does not check: audio lines short and at least 1 mm from digital ones, no vias in pads, width of the power tracks, two layers |
| `placement.py`, `template.py` | The picture above; the paper template |
| `aria-modules.*` | The result, for KiCad 9. Changes made in KiCad are lost when `generate.py` runs again |
