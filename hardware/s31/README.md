# Aria on one ESP32-S31

62 × 56 mm (the S3 board: 71 × 77 mm, 36 % less area), four layers, all parts on the top side. **Routed, all checks pass; first boards (REV 1) ordered on 2026-12-25, none built yet.** Background, risks and
findings: [docs/s31.md](../../docs/s31.md).

![Placement](preview/placement.png)

The front edge is at the bottom of the picture: left and right are as seen by somebody in front of the device.

A printed case for it: [case/](case/README.md). Soldering the first board and switching it on: [FIRST_POWER.md](FIRST_POWER.md).

## What changed from the S3 board

- One module instead of two. The audio chips and their quiet supply sit where the second one was, as far from the antenna as the board allows.
- The I2S lines go straight from the module to the audio chips; analog audio leaves them on the other side, towards the jacks.
- One antenna cut-out. Six touch springs in a cross, centred on the board, 11 mm apart; only the one for "down" is 3 mm nearer to the row, to make room for the line-in socket.
  The springs are not soldered: plain ones, 5 mm wide, 8 mm long and soft (about 0.4 N when pressed 1.5 mm), stand in slots in the lid and press on bare 5.5 mm pads. Between each spring and the lid lies a flat M3 washer (7 mm wide, 0.5 mm thick), which doubles the touch signal. Each pad keeps a 1 mm hole, for soldering a spring with a pin instead.
  Tin-plated pads do, gold (ENIG) stays clean for longer. Not tried on a real board yet.
- Line-in and line-out sit side by side, 11.7 mm from middle to middle and 0.2 mm between their bodies: room for plugs up to 11 mm thick. The slot for the pin of the left channel is 0.5 mm longer to the back than the drawings ask for: on sockets sold without a brand it sits about 0.4 mm further back. RESET and BOOT are inside, on the left seen from the front, and pressed from the top: only needed to rescue a board after a bad update. A basic part, so no fee. The lid may get a small hole above each.
- The wire holes for the knob and for the display are side by side at the front edge; one of the two front screws sits between them and the lights. The hole for the fourth screw is in front of the jacks, whose nuts hold that corner.
- Three RGB lights instead of six white ones; they shine out of the front, at its right end, 6.55 mm apart: microphone, source, network. Plain RGB, dimmed by the S31 far above hearing: addressable ones flicker at 1 kHz,
  which reaches the line-in through the 5 V supply (simulated). They are on when the pin is low. JLCPCB's fee for one "extended" part.
- One more light of the same kind shines out of the back, on the left seen from behind: power. It can turn red when something is wrong. Two white ones beside the audio sockets went on 2026-12-25, since the display and the source light say the same.
- **Optical output (TOSLINK).** Bought sockets are 10 mm tall and don't fit the thin case, so an ordinary 3 mm red LED (D34) shines straight into the cable, and a [guide in the case](case/README.md) holds the plug, which sits flush with the back.
  The S31 sends S/PDIF through the free half of I2S0; the LED lies between 3.3 V and 100 Ω (R62) to GPIO 0, 7 to 12 mA, on when the pin is low. Output only. **Works on an S3** (2026-12-25): music through a red LED on GPIO 17, a cable and a receiver, without a dropout. The firmware for it is `optical.c`; `firmware/test/optical` tests only the signal. Still open: the plug's fit in the printed guide.
  Take a clear, fast one of about 650 nm. A slot in the case holds it, its middle 3.85 mm above the board: solder it once the board lies in the case ([how](case/README.md#put-it-together)). Without it, everything else works. The fuse stands upright to make room, and nothing taller than a resistor lies in front of the LED: C39 stands beside the USB socket, clear of the plug and of the case's guide for it.
  Its legs stand 6 mm from the middle of the rear touch spring. `sim/touch.py` knows tracks only, so check on the first board that this button stays calm while the output runs.
- The display does not lie on the board as on the S3 board: it stands upright just in front of the edge, on the left, and hangs on four short wires. It covers 38 mm, the lights begin after that. The board got 8 mm shorter without the strip kept free for it.
- The outermost light and its resistors sit on a small arm in front of the antenna's cut-out: no ground there, and nothing nearer to the antenna than about 4.5 mm.
- The light sensor looks out of the left side, because on the right it would be beside the antenna. The microphone is behind the display's wire holes.
- USB protection is the same chip (SRV05-4, no fee at JLCPCB), but with one channel on each line instead of two: 3.5 pF, because the S31's USB is High-Speed.
- Line-in is divided by 10 k and 10 k instead of 10 k and 12 k: 0.7 dB less level, but 2 Vrms still just fit with a weak USB supply (4.75 V at the plug, 0.6 A; calculated: 4.4 V at the ADC are enough even with
  the worst tolerances, before it was 4.75).
- The ADC's 3.3 V pin has 2.2 uF beside its 100 nF; the S3 board has only the 100 nF. TI recommends 10 uF, but the converter allows 47 uF in total and this makes 46.6.
- The DAC has 2.2 uF more beside each of CPVDD and DVDD, which on the S3 board have only 100 nF nearby. That makes 7.9 uF on the quiet 3.3 V; the LP5907, the substitute for its regulator, allows 10.
- The name is on the top behind the wire holes, a small logo between the converters and the springs.

## Working on it

```bash
./build.sh place      # draw, run the checks, make preview/placement.png; does not route
```

Tools: [docs/setup.md](../../docs/setup.md). The placement was made with KiCad 10.0.1, whose board file KiCad 9 cannot open; the scripts are written to
run with either (tried with 10 only).
For the module in the picture, get Espressif's 3D model (12 MB, not in this repository):

```bash
curl -L --create-dirs -o out/ESP32-S31-WROOM-1.step https://raw.githubusercontent.com/espressif/kicad-libraries/main/3dmodels/espressif.3dshapes/ESP32-S31-WROOM-1_V1_0.STEP
```

## Pins

| Function | GPIO |
| --- | --- |
| Audio, I2S1: BCK, LRCK, data to the DAC, MCLK, data from the ADC | 37, 38, 39, 40, 25 |
| DAC mute (XSMT) | 7 |
| Microphone, I2S0: clock, data | 24, 23 |
| Display and light sensor: SCL, SDA | 56, 57 |
| Knob (optional, EC11): A, B, SW. Turning = volume, pressing = play/pause, twice next, three times back, held = pair a phone | 22, 21, 20 |
| CC1, CC2, 5 V × 0.313 (ADC1, reads up to about 2 V) | 43, 45, 47 |
| Plug in line-in, line-out | 35, 6 |
| RGB lights, on when low (red, green, blue): microphone; source; network; power | 46, 44, 42; 51, 54, 50; 53, 52, 55; 4, 3, 2 |
| Optical output, on when low | 0 |
| Free | 5 |
| Touch: the row (four), up, down | 12, 13, 8, 10; 11, 9 |
| UART: TX, RX (connector DEBUG) | 58, 59 |
| USB-C | module pads 54 (D-), 55 (D+) |
| USB serial/JTAG on test pads J-, J+ | 33, 34 |
| BOOT button | 61 |

Free at the edge: 1; under the module: 14 to 19, 48, 49. Leave 36 and 60 open (flash voltage, start-up mode).

If the pads under the module fail, the board can still be flashed through the DEBUG connector (serial adapter, 3.3 V signals) or the test pads J- and J+.

## Drawn by script

Drawn by `generate.py` from `design.py` and locked, so that the router keeps it:

- **USB:** D+ and D- as a pair, 0.25 mm wide and 0.15 mm apart, which makes about 81 Ω (`sim/usb.py`, for JLCPCB's 0.21 mm of 7628 with solder mask and the ground beside it; 73 to 91 with their tolerances; USB wants 90 ± 10 %, but the signal keeps its limits at this length). 29.5 and 30.1 mm long.
  They run through the protection chip and the two 0 Ω resistors on the top, then below the power converter on the bottom, half way between two springs. Two vias each, with a ground via beside each.
  On the bottom the layer next to them is the 3.3 V one, not ground: Espressif prefers ground, but there is no way on the top.
- **Heat:** twelve vias in the gaps between the module's nine ground pads (Espressif asks for nine).
- `check.py` watches both, and that no via is in or right beside pads 42 to 61.
- The small parts are fixed where the owner agreed to them (`AGREED` in `design.py`); five moved a few millimetres for the touch lines and the USB ground.
- **Touch lines** from the module to their resistors: side by side, 0.6 mm between them, without a crossing. The order of the six pins was chosen for that.
- A ground via of its own for the USB protection chip.
- **Damping of the 5 V input** (C38 and C39, 22 µF, each in series with 1 Ω: R60, R61), right behind the fuse: a thick cable at a live USB-A port would swing up to 7.8 V, the converter stands 6. Now 5.2 V, with one of them missing 5.8. Basic parts, about ₹11 per board.
- **Ground vias for the static discharge**: one at each of the four diodes D30 to D33 (H5VSD3B, 5 V both ways, 1.5 pF, a preferred part), which sit at the contacts of the audio sockets, and one at C40, 100 nF from VBUS to ground at the USB socket, against radio noise on the cable. About ₹20 per board together.
- Four lines of the lights from pads under the module to a via each.
- The power converter's feedback and most of the left input (`DRAWN` in `design.py`), because the router led both in wide detours.

## Routing

```bash
./build.sh keep                                            # draws, takes the kept routing (routing.ses), checks and exports
FREEROUTING=/path/to/freerouting-cli ./build.sh            # routes anew; needed when a part moved
ORDER=7 FREEROUTING=... ./build.sh                         # with the nets in another order
```

The router finds another way for every order in which it gets the nets, and some are better than others. `routing.ses` was the best of 130 made on 2026-12-24, ten at a
time, one minute each: 20 of them connected everything and passed every check; among those it counted how long quiet lines run beside noisy ones, the length of the tracks and the vias.
A number does not give the same routing twice, because KiCad shuffles the board file whenever it is drawn. After the damping of the 5 V input was added, it was routed again, after the diodes at the audio sockets and C40 once more, a third time after the buttons had moved inside and the sockets apart, and a fourth time for the mirrored lights on the back: the quietest of 14 attempts, 12 of which passed all checks. A fifth time for the shorter board: one of 14 attempts, 7 of which passed all checks and came out almost equal. The two lights at the audio sockets were taken out of `routing.ses` later; nothing else moved. The optical output, the turned fuse and a line of the debug connector 0.15 mm beside its old way were drawn into it by hand; so were the few lines of the power light, when it moved 0.65 mm to stand exactly behind the outermost front light.
So copy a good `out/aria-s31.ses` to `routing.ses`.

Things to know about Freerouting 2.6.0, all taken care of by `route.py` and `build.sh`:

- It puts vias into the soldering pads, where they suck the solder away, although KiCad's file says no. `via_touching_pad=false` stops that; `via_in_pad=false` alone does not.
- It then counts the same 41 violations every time, among them the heat vias, which touch the module's ground pads on purpose. KiCad's own check, which decides, finds none.
- It reports usage data to its makers unless told not to.
- Everything is connected after half a minute; what follows only shortens tracks.

## Simulations

```bash
PYTHON=/path/to/python-with-pcbnew ./sim/run.sh      # all of them, in about 20 seconds; results in out/sim/
```

Needs a C compiler and the ngspice library that comes with KiCad (its place on a Mac is set; elsewhere give `NGSPICE=/path/to/libngspice.so`). Results for the routing of 2026-12-24, relative to full scale; the ADC's own noise is at -99 dB:

| Script | Question | Result |
| --- | --- | --- |
| `crosstalk.py`, `i2s_leak.c` | How much of the ADC's data line gets into the line-in? | -112 dB in silence, -121 dB with music |
| `crosstalk.py` | What reaches the line-in from the optical output? | nothing measurable: no quiet audio line runs near it |
| `crosstalk.py` | Left into right at the line-in, worst case (20 kHz) | -95 dB |
| `audio.py` | Line-in and line-out: level and frequency response | flat within 0.1 dB from 20 Hz to 20 kHz; 2 Vrms fit |
| `supply_lines.py`, `ground.py` | Resistance of the supply lines, voltage in the ground plane | 57 mΩ from the fuse to the audio supply's bead; 1.4 mV per ampere of the module at the ADC |
| `supply_noise.py` | Wi-Fi bursts on the 5 V supply | -74 to -94 dB in the line-in; measured on a module without this board's filter: -75 to -95 dB, see [below](#before-ordering) |
| `gerber.py` | Do the factory's files, read without KiCad, make the circuit of the schematic? | all 413 pins and 122 nets; nothing cut, nothing joined, within JLCPCB's limits |
| `usb.py` | USB at 480 Mbit/s: signal at both ends | at least 325 mV sending (300 needed) and receiving (150 needed) |
| `power.py` | 5 V input when a cable is plugged in | at most 5.4 V, with a thick cable at a live USB-A port of 5.5 V; the converter allows 6 (8.2 V without C38 and C39) |
| `power.py` | 3.3 V converter: start, Wi-Fi bursts, ripple | never below 3.16 V (3.0 needed), ripple about 3 mV, no pulses in the audible range |
| `tolerance.py` | Every part at the edge of its tolerance: supply, USB-C current, plug detection, reset, I2C, lights, optical output | all within limits |
| `heat.py` | Temperature in a closed case | 20 to 25 °C above the room while playing; 54 °C if Wi-Fi sent without a pause |
| `emc.py` | Radio noise of converter and clocks against the limit for homes (CISPR 32 class B), at 3 m | clocks and data 6 dB below or better, the optical output 18, converter 11, 5 V through a USB cable without shield 14 (3 without C40) |
| `esd.py` | Static discharge (4 kV) into the contacts of the sockets, compared with the chips' factory test | audio sockets: a tenth at most (without D30 to D33 3.2 times as much into the DAC, 2.8 times into the module); **USB data: up to 7 times, uncertain**, as the data sheet does not say what the module's USB pins stand |
| `touch.py`, `touch.c` | A finger on the 1.8 mm lid, and the wires beside the touch lines | a finger adds 0.27 pF, 2.2 to 2.9 % (ESP-IDF's example needs 1.5, Espressif's guide asks for 3): **works, with little to spare**; a 7 mm washer on the spring doubles it. All other wires beside a line together: at most 12 % of a finger |

The Wi-Fi noise of `supply_noise.py` is an estimate: the PCM1808's datasheet does not say how well it suppresses noise on its supply, so 40 and 60 dB are assumed. The measurement below fits that range.
The converter's control, the cables and the cooling by air are assumptions too (each script names its own), so the numbers of `power.py` and `heat.py` are estimates.
For the firmware: with nothing in the line-out, loud bass can lift the plug detection for part of a wave. Take a plug as real only after 200 ms without a break.
`emc.py` and `esd.py` are no compliance test, which needs a lab and real boards. `emc.py` may be off by 10 dB either way: the speed of the chips' edges and the converter's ringing are assumed. It leaves out the module's own radio.
`touch.py` assumes 5 pF in the module and the chip, a grounded finger and a spring that touches both ends: 0.05 mm of air at the pad leaves a third of the signal.
Not simulated: the antenna, and how well the board withstands radio from outside. `tracks.txt` is made with `tracks.c`, for JLCPCB's 0.21 mm to the next plane.
Run them again after a new routing.

`gerber.py` needs a Pillow that draws polygons right: 10.2.0 does, 11.1.0 (in KiCad's Docker image) reports copper joined at (22.5, 13.3) where the gap is 0.2 mm.
Checked again on 2026-12-25 on another computer (Linux, KiCad 10.0.1) for the routing with the optical output: DRC and ERC without errors, also with all copper areas filled anew, `wiring.py` and `check.py` ok, the factory files the same as a fresh export and all 122 nets right.

## Before ordering

State on 2026-12-25: ready to order. The plan: 10 boards, green (JLCPCB's Economic service takes four layers in green only; black needs the Standard one, about 60 dollars more), the DAC chip soldered by hand (below).

- **Tried on an S3 with modules:** line-in with music, its noise with Wi-Fi (table below), the optical output with an LED, cable and receiver. The firmware with both builds for the S31.
- **Accepted risk:** nothing has run on an S31 yet, and no dev board is at hand. Solder the first two boards by hand and try them before the rest. Before ordering, look for a newer datasheet and errata of the S31.
- **Not tried:** touch through the lid with a real spring, the light sensor, the knob, the microphone, Bluetooth, static discharge on USB, the plug's fit in the printed guide.
- **Jacks:** PJ-324M with 5 pins; the slot for the left channel's pin allows for unbranded ones. **Display:** hangs on wires, which can be crossed if its pins are in another order. Read its GND and VCC before the first power-up: swapped, they destroy it.

What Wi-Fi leaves in the line-in was measured on 2026-12-25 and is no reason to wait: a PCM1808 module with loose wires on an S3-PRO, inputs on GND (`firmware/test/linein`), relative to full scale, the worse channel:

| Wi-Fi | Noise, 20 Hz to 20 kHz | As heard (A-weighted) | Loudest 5 ms |
| --- | --- | --- | --- |
| off | -92 dB | -94 dB | -90 dB |
| on, idle: line-in playing here | -92 dB | -95 dB | -79 dB, twice in 8 s |
| receiving 1.5 Mbit/s | -84 dB | -90 dB | -76 dB |
| sending 1.5 Mbit/s: line-in on one more Aria | -79 dB | -88 dB | -76 dB |
| sending 3 Mbit/s: on two more | -77 dB | -85 dB | -75 dB |
| sending 24 Mbit/s, more than music ever needs | -68 dB | -81 dB | -74 dB |

It is the same on both channels, so it probably comes in through the supply, and most of it lies below 100 Hz. The module has no filter there. This board has one (10 ohm and 54 uF, calculated: 11 dB less at 1 kHz, 20 dB at 3 kHz, but nothing below 100 Hz).
The S31 is another chip on another board, so measure again on the first one.

JLCPCB's files hold everything except the display, the red LED and the debug connector (`FACTORY_SKIP` in `design.py`); unlike on the S3 board that includes the fuse and the two buttons.
How to order is in [the S3 board's README](../s3/README.md#ordering); tick J1 (USB-C) and U9 (microphone) in the parts list, they are left out at first. **Untick U1 (module), U4 (DAC), J6 and J7 (audio sockets)** and solder them by hand: they are in the files for later orders.

| Unticked for now | At JLCPCB on 2026-12-25 | Leave it ticked when |
| --- | --- | --- |
| U1, module | C55371224, none in stock, **Standard service only**, with X-ray | it is in stock and the order is Standard. JLCPCB has no drawing of it yet: check its place and direction in the preview |
| U4, DAC | C107671, none in stock, Economic too | it is in stock |
| J6, J7, audio sockets | PJ-324M0 (XKB, C2884986), 1,276 pieces, $0.45 each from 10, Economic too | wanted. Pins fit; it is 6.45 mm high, so try one in the case first |

**Parts in stock on 2026-12-25** (look again on the day of the order):

- At JLCPCB all 39 types but one: the DAC **PCM5102A (U4) is sold out**, as C107671 and as C1520792. At DigiKey India there is none either (1,305 expected on 2027-01-25, 695 on 2027-02-11), nor at TI.
- So U4 is soldered by hand, before the module, while there is room around it. robu.in has the PCM5102APWR (198 rupees each from 10, with GST), Mouser India 2,451 pieces; the chip of a PCM5102 module that has been heard playing
  does as well (also without the A: DVDD has 3.3 V here). It stays in JLCPCB's files for later orders (above).
- JLCPCB has the PCM5100A (C131154, 792 pieces): it fits (`FACTORY_PART`), with 100 dB of dynamic range instead of 112.
- The module ESP32-S31-WROOM-1-N16R16V: 2,465 pieces at DigiKey India, about 790 rupees.
