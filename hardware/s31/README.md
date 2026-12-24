# Aria on one ESP32-S31

62 × 64 mm (v1: 71 × 77 mm, 27 % less area), four layers, all parts on the top side. **Routed, all checks pass; not built.** Background, risks and
findings: [docs/s31.md](../../docs/s31.md).

![Placement](preview/placement.png)

The front edge is at the bottom of the picture: left and right are as seen by somebody in front of the device.

## What changed from v1

- One module instead of two. The audio chips and their quiet supply sit where the second one was, as far from the antenna as the board allows.
- The I2S lines go straight from the module to the audio chips; analog audio leaves them on the other side, towards the jacks.
- One antenna cut-out. The cross of six touch springs has kept its shape, 11 mm apart, centred on the board.
- The knob's holes are at the front edge. The hole for the fourth screw is in front of the jacks, whose nuts hold that corner.
- Three RGB lights instead of six white ones; they shine out of the front, at its right end, 6.4 mm apart: microphone, source, network. Plain RGB, dimmed by the S31 far above hearing: addressable ones flicker at 1 kHz,
  which reaches the line-in through the 5 V supply (simulated). They are on when the pin is low. JLCPCB's fee for one "extended" part.
- The power light is a fourth RGB light of the same kind, out of the back: it can turn red when something is wrong. The lights beside the jacks shine upwards and are on their outer sides as on v1, level with each other.
- The display can lie on the board as on v1, or stand upright just in front of the edge, on the left, with four wires to the same holes. It covers the first 38 mm from the left side then; the lights begin after that.
- USB protection is the same chip (SRV05-4, no fee at JLCPCB), but with one channel on each line instead of two: 3.5 pF, because the S31's USB is High-Speed.
- Line-in is divided by 10 k and 10 k instead of 10 k and 12 k: 0.7 dB less level, but 2 Vrms still just fit with a weak USB supply (4.75 V at the plug, 0.6 A; calculated: 4.4 V at the ADC are enough even with
  the worst tolerances, before it was 4.75).
- The ADC's 3.3 V pin has 2.2 uF beside its 100 nF; v1 has only the 100 nF. TI recommends 10 uF, but the converter allows 47 uF in total and this makes 46.6.
- The DAC has 2.2 uF more beside each of CPVDD and DVDD, which on v1 have only 100 nF nearby. That makes 7.9 uF on the quiet 3.3 V; the LP5907, the substitute for its regulator, allows 10.
- The name moved under the display; there is no free area for it elsewhere on the top.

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
| Knob: A, B, SW | 22, 21, 20 |
| CC1, CC2, 5 V × 0.313 (ADC1, reads up to about 2 V) | 43, 45, 47 |
| Plug in line-in, line-out | 35, 6 |
| RGB lights, on when low (red, green, blue): microphone; source; network; power | 46, 44, 42; 51, 54, 50; 53, 52, 55; 4, 3, 2 |
| White lights beside line-in, line-out | 5, 0 |
| Touch: the row (four), up, down | 12, 13, 8, 10; 11, 9 |
| UART: TX, RX (connector DEBUG) | 58, 59 |
| USB-C | module pads 54 (D-), 55 (D+) |
| USB serial/JTAG on test pads J-, J+ | 33, 34 |
| BOOT button | 61 |

Free at the edge: 1; under the module: 14 to 19, 48, 49. Leave 36 and 60 open (flash voltage, start-up mode).

If the pads under the module fail, the board can still be flashed through the DEBUG connector (serial adapter, 3.3 V signals) or the test pads J- and J+.

## Drawn by script

Drawn by `generate.py` from `design.py` and locked, so that the router keeps it:

- **USB:** D+ and D- as a pair, 0.25 mm wide and 0.15 mm apart, which makes about 89 Ω (calculated for JLCPCB's 0.21 mm of 7628; USB wants 90 ± 10 %). 29.5 and 30.1 mm long.
  They run through the protection chip and the two 0 Ω resistors on the top, then below the power converter on the bottom, half way between two springs. Two vias each, with a ground via beside each.
  On the bottom the layer next to them is the 3.3 V one, not ground: Espressif prefers ground, but there is no way on the top.
- **Heat:** twelve vias in the gaps between the module's nine ground pads (Espressif asks for nine).
- `check.py` watches both, and that no via is in or right beside pads 42 to 61.
- The small parts are fixed where the owner agreed to them (`AGREED` in `design.py`); five moved a few millimetres for the touch lines and the USB ground.
- **Touch lines** from the module to their resistors: side by side, 0.6 mm between them, without a crossing. The order of the six pins was chosen for that.
- A ground via of its own for the USB protection chip.
- Four lines of the lights from pads under the module to a via each.

## Routing

```bash
./build.sh keep                                            # draws, takes the kept routing (routing.ses), checks and exports
FREEROUTING=/path/to/freerouting-cli ./build.sh            # routes anew; needed when a part moved
ORDER=7 FREEROUTING=... ./build.sh                         # with the nets in another order
```

The router finds another way for every order in which it gets the nets, and some are better than others. `routing.ses` is the best of 130 made on 2026-12-24, ten at a
time, one minute each: 20 of them connected everything and passed every check; among those it counted how long quiet lines run beside noisy ones, the length of the tracks and the vias.
A number does not give the same routing twice, because KiCad shuffles the board file whenever it is drawn. So copy a good `out/aria-s31.ses` to `routing.ses`.

Things to know about Freerouting 2.6.0, all taken care of by `route.py` and `build.sh`:

- It puts vias into the soldering pads, where they suck the solder away, although KiCad's file says no. `via_touching_pad=false` stops that; `via_in_pad=false` alone does not.
- It then counts the same 41 violations every time, among them the heat vias, which touch the module's ground pads on purpose. KiCad's own check, which decides, finds none.
- It reports usage data to its makers unless told not to.
- Everything is connected after half a minute; what follows only shortens tracks.

## Simulations

```bash
PYTHON=/path/to/python-with-pcbnew ./sim/run.sh      # all of them, under half a minute; results in out/sim/
```

Needs a C compiler and the ngspice library that comes with KiCad (its place on a Mac is set; elsewhere give `NGSPICE=/path/to/libngspice.so`). Results for the routing of 2026-12-24, relative to full scale; the ADC's own noise is at -99 dB:

| Script | Question | Result |
| --- | --- | --- |
| `crosstalk.py`, `i2s_leak.c` | How much of the ADC's data line gets into the line-in? | -105 dB in silence, -114 dB with music |
| `crosstalk.py` | Left into right at the line-in, worst case (20 kHz) | -95 dB |
| `audio.py` | Line-in and line-out: level and frequency response | flat within 0.1 dB from 20 Hz to 20 kHz; 2 Vrms fit |
| `supply_lines.py`, `ground.py` | Resistance of the supply lines, voltage in the ground plane | 60 mΩ from the fuse to the audio supply's bead; 1.4 mV per ampere of the module at the ADC |
| `supply_noise.py` | Wi-Fi bursts on the 5 V supply | **-74 to -94 dB in the line-in: open** |

The last one is an estimate: the PCM1808's datasheet does not say how well it suppresses noise on its supply, so 40 and 60 dB are assumed. Only a measurement settles it.
Not simulated: noise of the power converter, radio interference, the antenna. `tracks.txt` is made with `tracks.c`, for JLCPCB's 0.21 mm to the next plane.
Run them again after a new routing.

## Before ordering

Everything in [v1's list](../v1/README.md#before-ordering) about jacks, display, springs and light sensor holds here too. Also: look for a newer datasheet and errata of the S31, and try Wi-Fi with Bluetooth on a dev board.
Measure what Wi-Fi leaves in the line-in: a PCM1808 module on an S3 board, recording silence while Wi-Fi is busy.
