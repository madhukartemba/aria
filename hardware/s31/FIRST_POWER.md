# First board: solder it and switch it on

For the boards as JLCPCB delivers them (REV 1): without the module, the DAC and the audio sockets. In this order a fault shows up while
little is lost: the supply is checked before the module is on. **Nothing here has been tried on a real board yet**; numbers are calculated
unless it says otherwise. Correct this page while you work. Do one board completely before the others.

## Have ready

- Multimeter, hot air, soldering iron, flux, solder paste (best with a stencil for the module), a preheater or hot plate, magnifier
- USB-C cable that carries data, and a USB power meter or a supply with a current limit
- USB-serial adapter **with 3.3 V signals** for the UART connector: the second way in if USB does not work
- A stereo cable with two 3.5 mm plugs, headphones
- The test program, built before the first board is on the table:

```bash
. ~/esp/esp-idf/export.sh && cd firmware/test/board && idf.py --preview build
```

## 1. The board as it came

Test pads are on the underside and labelled. **Without power**, measure against GND; a short beep while a capacitor charges is fine:

| Between GND and | Wanted |
| --- | --- |
| VBUS, 5V, 5VA | no lasting beep |
| 3V3, 3V3A | no lasting beep |

Look at the parts under the magnifier: U3, U5, U6, U7 the right way round (dot at the dot), no bridges at the USB socket.

Now **power it** through USB-C, with the meter in between. The converters run without the module:

| Pad | Wanted |
| --- | --- |
| VBUS, 5V, 5VA | 4.7 to 5.3 V |
| 3V3 | 3.2 to 3.45 V |
| 3V3A | 3.25 to 3.35 V |
| EN, BOOT | like 3V3; 0 V while the button is pressed |
| Current | about 20 mA, mostly the ADC. Over 100 mA: unplug, something is wrong |

Turn the USB-C plug over and look at the 5 V again. **Do not go on until all of this is right:** a wrong supply destroys the module.

## 2. The DAC (U4)

While there is room around it. Pin 1 to the mark. Afterwards, without power: no bridges between neighbours, no lasting beep between 3V3A and GND.
With power: 3V3A as before.

## 3. The module (U1)

1. Cover the microphone (U9, behind the display's holes) and its hole on the underside with heat-resistant tape. It must not be washed or blown into.
2. Little paste on the pads underneath: too much makes bridges nobody can see. The large ground pads need the least.
3. Antenna over the cut-out. Warm the board from below, then hot air until the module settles by itself. Do not press it down.
4. Touch up the 40 joints at the edge with the iron.
5. Without power: no lasting beep between 3V3 and GND. With power: 3V3 as before, and nothing gets hot.

## 4. The test program

Hold **BOOT**, tap **RESET**, let go of BOOT. The computer should show a new serial port, `/dev/cu.usbmodem…` on a Mac:

```bash
ls /dev/cu.*
```

```bash
idf.py --preview -p /dev/cu.usbmodemXXXX flash
```

Tap **RESET**. (Through the USB-C socket the chip cannot always restart itself.) If no port shows up, take the second way in: the UART connector
(GND, TX, RX, 5V; the adapter's RX goes to TX and the other way round), again with BOOT and RESET.

The light at the back is blue while it tests itself, less than half a minute. Then **green**: nothing failed; **red**: something did.
Read what it says (it is printed again whenever the port is opened):

```bash
idf.py --preview -p /dev/cu.usbmodemXXXX monitor
```

| Line | What it says |
| --- | --- |
| Joints | bridges between any two of 38 pins, pins stuck at 0 or 3.3 V, and open joints at the seven pins that have a resistor on the board |
| Chip, Flash, PSRAM | the module itself; all of the free PSRAM is written and read twice |
| 5 V, USB-C CC | supply, and what the charger offers |
| Front lights | whether a current gets through each of the nine colours |
| Light sensor, Display | whether they answer |
| Line-in chip, Microphone | whether they send changing numbers |
| Touch | readings at rest. There is nothing to compare them with yet: write them down |
| Wi-Fi | networks in reach |
| USB data | whether the hidden pads 54 and 55 are soldered |

`look` means that the program cannot decide it. An open joint at the other pins cannot be seen electrically: the lines above and the tests by hand find it.

## 5. The rest, and the tests by hand

Solder the audio sockets, the display's four wires and, if wanted, the red LED for the optical output ([how](case/README.md#put-it-together)).
**Read GND and VCC on the display first**: some modules have them swapped, which destroys them. The board's holes are GND, VCC, SCL, SDA.

Then one key each, in the monitor:

| Key | Test |
| --- | --- |
| `l` | every colour of the four lights |
| `d` | every dot of the display, and which way up it is |
| `j` | BOOT, knob, plugs in the sockets, light sensor |
| `t` | the six touch pads, with a finger on the bare metal |
| `s` | sound: left, right, both. Start with quiet headphones |
| `c` | LINE OUT to LINE IN with the cable: level, sides, noise |
| `i`, `m` | levels of the line-in and of the microphone |
| `o` | optical output: bare light, then 1 kHz |
| `p` | supply; turn the USB-C plug over meanwhile |
| `w` | Wi-Fi again and again: with and without the lid |

## 6. Aria

```bash
cd ../.. && idf.py --preview -B build-s31 -D SDKCONFIG=sdkconfig.s31 -D IDF_TARGET=esp32s31 -p /dev/cu.usbmodemXXXX flash
```

From then on updates go over Wi-Fi (`AGENTS.md`). To run the test program on a board that already has Aria, send it like an update; the next restart brings Aria back:

```bash
curl --data-binary @test/board/build/board_test.bin http://aria.local/ota
```

What to try first, because it could only be calculated so far: sound at 44.1, 48 and 96 kHz, USB sound from a Mac and from Windows, the equalizer's load
(`GET /api/eq`), the touch points through the lid, the lights, the knob, the sound check in Settings, Bluetooth from a phone and to headphones, and how fast Wi-Fi still is while Bluetooth plays ([docs/s31.md](../../docs/s31.md)).

## Write down

Per board: its number, revision of the chip, 3V3 and 3V3A, current when idle, the six touch readings, noise from `c`, Wi-Fi with and without the lid.
The second board tells whether the first was normal.

## If something is wrong

| What | Look at |
| --- | --- |
| No serial port with BOOT | another cable (many only charge), 3V3, EN; then the UART connector. If that works, the pads under the module are the fault |
| `held at 0 V` at one pin | a bridge to the ground pads at the module's corner, or a pressed button |
| Two pins `are joined` | neighbours in the list: solder wick and flux. Not neighbours: under the module, or at the part they lead to |
| `does not reach the board` | that pad of the module; then the resistor it leads to |
| PSRAM or Flash wrong | nothing outside the module is involved: supply under load, else the module |
| No sound out, line-in works | U4: XSMT (pin 17), its supply (3V3A), DIN |
| Line-in chip sends nothing | MCLK, BCK and LRCK test pads; 5 V at U3 |
| Light sensor and display both missing | SDA and SCL (pads 38, 39), a bridge at the display's holes |
| Restarts as soon as Wi-Fi starts | 3V3 drops: L1, U5, a weak USB port or cable |
