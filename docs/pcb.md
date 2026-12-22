# Aria PCB, revision A

**For later: version 2.** First comes [hardware/carrier](../hardware/carrier/README.md), a board for
ready-made modules, on which the firmware for line-in, Bluetooth, touch and display is written. This
one, with bare chips and hand-assembled with hot air and a stencil, follows when that works. Its pin
map is older than the carrier's: take the carrier's.

Status: design draft (2026-12-22). No schematic or layout yet, nothing built. Line-in,
Bluetooth and the front panel have no firmware yet either; see "Before ordering".

One board with everything from the "Full build" in [wiring.md](wiring.md): an
ESP32-S3-WROOM-1 (Wi-Fi, USB, audio), an ESP32-WROOM-32E (Bluetooth Classic, touch, IR),
a DAC for line-out and an ADC for line-in. The S3 has no Bluetooth Classic, so it needs
the second chip to receive music over Bluetooth.

```
 USB-C ─┬─ D+/D- ───────────────► ESP32-S3-WROOM-1 ── I2S ──► PCM510xA ──► line-out
        │                           │  ▲  ▲      ▲
        └─ 5 V ─┬─ buck 3.3 V       │  │  │      └── I2S ◄── PCM1808 ◄── line-in
                ├─ LDO 3.3 V analog │  │  └─ I2S (Bluetooth audio) ─┐
                └─ bead, 5 V analog └──┴─ UART, EN, BOOT ── ESP32-WROOM-32E ◄─ touch, IR
```

All Arias talk to each other through the home router. The S3 does all Wi-Fi and the
ESP32 only Bluetooth, so neither radio is shared between two jobs.

## Power

| Rail | Source | Feeds |
| --- | --- | --- |
| 5 V | USB-C, 5.1 kΩ from CC1 and CC2 to GND each, 2 A polyfuse | everything below, NeoPixel |
| 3V3 | TLV62569 buck, 2.2 µH, 100 kΩ / 22 kΩ feedback (3.33 V) | both modules, OLED, BH1750, IR, PCM1808 VDD |
| 3V3A | LP5907-3.3 from the filtered 5 V | DAC AVDD, CPVDD, DVDD |
| 5VA | 5 V through a ferrite bead, 10 µF + 0.1 µF | PCM1808 VCC, LP5907 input |

- A linear regulator for the radios would waste a third of the power as heat, hence the buck.
- TLV62569: 10 µF in, 22 µF out next to the chip. Its datasheet allows 10–47 µF at the
  output, so use 10 µF + 0.1 µF at each module, not 22 µF.
- LP5907: 1 µF in and out, and **no more than 10 µF in total on 3V3A**.
- PCM1808 VCC must stay above 4.5 V: short, wide 5 V path, and a decent cable.
- Put a 0 Ω link in the ESP32's 3V3, so it can be cut off or its current measured.

## Pin map

The S3 keeps the pins of [wiring.md](wiring.md), so the current firmware runs unchanged.

| S3 GPIO | Net |
| --- | --- |
| 4, 5 | I2S BCK, LRCK (DAC and ADC), 33 Ω in series at the S3 |
| 6 | DAC DIN, 33 Ω in series |
| 18 | ADC SCK (256 × fs), 33 Ω in series |
| 39 | ADC OUT |
| 48 | DAC XSMT, 47 kΩ to GND |
| 21, 38, 47 | ESP32 GPIO 26, 25, 23: Bluetooth audio BCK, WS, DATA (ESP32 is master) |
| 13 | ESP32 GPIO 22: audio *to* the ESP32, for Bluetooth transmit (headphones, speakers) |
| 9, 10 | ESP32 GPIO 3 (RX0), GPIO 1 (TX0), 1 kΩ in series each |
| 11, 12 | ESP32 EN, GPIO 0 (open-drain) |
| 15, 16 | I2C SDA, SCL, 2.2 kΩ to 3V3 |
| 17 | NeoPixel data, 330 Ω in series |
| 41, 42 | Playing LED, Wi-Fi LED (active high, 1 kΩ) |
| 19, 20 | USB D−, D+ through the USBLC6 |
| 43, 44 | UART0 TX, RX: 4-pin header with GND and 3V3 (logs, flashing) |
| 0, EN | BOOT and RESET buttons; EN has 10 kΩ to 3V3 and 1 µF to GND |
| 1, 2, 7, 8, 14 | Spare, to test pads |
| 3, 35–37, 40, 45, 46 | Not connected (strapping, PSRAM, unused) |

| ESP32 GPIO | Net | Compared with wiring.md |
| --- | --- | --- |
| 26, 25, 23, 22 | I2S link: BCK, WS, DATA out, DATA in | same |
| 1, 3, 0, EN | Control link and updates; 10 kΩ pull-ups on 0 and EN, 1 µF on EN; test pads | same |
| 4, 13, 14, 27, 32, 33, 15, 2 | Touch pads 1–8 | **moved** to pins with built-in touch sensing |
| 34 | IR receiver | **moved** from 33 |
| 12 | Not connected (must be low at boot) | |

These touch pins work either with bare copper pads, no TTP224 needed, or with TTP224
modules. Keep GPIO 2 on the last pad: a TTP224 pressed there while the S3 updates the
ESP32 would block the ROM bootloader (the update is then retried).

## USB, buttons and flashing

One USB-C port carries power and USB audio. There is no USB-serial chip. Ways to flash
the S3:

- First time, or if it is bricked: hold BOOT, tap RESET, flash over the USB-C port.
- UART header with a 3.3 V USB-serial adapter: the same flow as the devkit's "UART"
  port, but with the BOOT and RESET buttons. Leave the adapter's 3.3 V wire off when
  USB-C is plugged in.
- OTA over Wi-Fi.

The ESP32 is flashed by the S3. Until that firmware exists, use its test pads (TX0, RX0,
EN, GPIO 0, GND).

## Audio out: PCM510x

The footprint takes the whole family; all are 20-pin TSSOP with the same pins, circuit
and firmware:

| Part | SNR | Notes |
| --- | --- | --- |
| **PCM5102A** | 112 dB | Preferred. In production, but out of stock at JLCPCB |
| PCM5102 | 112 dB | Works the same with DVDD at 3.3 V, as here. TI: not recommended for new designs |
| PCM5101A | 106 dB | |
| PCM5100A | 100 dB | In stock at JLCPCB, good enough to test the board |

| Pin | Connection |
| --- | --- |
| 1 CPVDD, 8 AVDD, 20 DVDD | 3V3A, 0.1 µF each at the pin, plus one shared 2.2 µF |
| 2 CAPP, 4 CAPM | 2.2 µF between them |
| 5 VNEG | 2.2 µF to GND |
| 18 LDOO | 1 µF to GND |
| 3, 9, 19 | GND |
| 10 DEMP, 11 FLT, 12 SCK, 16 FMT | GND (SCK floating or badly grounded = silence) |
| 13 BCK, 14 DIN, 15 LRCK, 17 XSMT | S3 GPIO 4, 6, 5, 48 |
| 6 OUTL, 7 OUTR | 470 Ω, then 2.2 nF C0G to GND, then the jack |

The output is ground-centred, so no DC-blocking capacitors. It is a line output (2.1 Vrms).

## Audio in: PCM1808

| Pin | Connection |
| --- | --- |
| VCC | 5VA, 10 µF + 0.1 µF |
| VDD | 3V3, 10 µF + 0.1 µF |
| VREF | 10 µF + 0.1 µF to AGND |
| FMT, MD0, MD1 | GND (I2S, slave) |
| SCKI, BCK, LRCK, DOUT | S3 GPIO 18, 4, 5, 39 |
| VINL, VINR | From the jack through the network below |

The chip clips at 3 Vp-p (1.06 Vrms) but many line outputs reach 2 Vrms. Per channel:

    jack ── 10 kΩ ──┬── 10 µF ──► VIN
                    ├── 12 kΩ ── GND
                    └── 220 pF C0G ── GND

With the ADC's 60 kΩ input this halves the signal: 2 Vrms arrives as 2.8 Vp-p, just
below clipping, and the source sees 20 kΩ. A phone at 1 Vrms peaks around −6.5 dBFS, to
be made up in firmware.

## Connectors

| Connector | Pins |
| --- | --- |
| USB-C | Power and USB audio |
| Line-in, line-out: TRRS 3.5 mm | Tip = left, ring 1 = right, ring 2 + sleeve = GND |
| I2C, JST SH 4-pin (Qwiic order) | GND, 3V3, SDA, SCL: OLED and BH1750 |
| Touch, 2.54 mm 1×10 | 3V3, GND, pads 1–8 |
| IR, 2.54 mm 1×3 | OUT, GND, 3V3 (through 100 Ω, with 10 µF) |
| NeoPixel, 2.54 mm 1×3 | 5 V through a 1N4148W, data, GND |
| UART0, 2.54 mm 1×4 | GND, TX, RX, 3V3 |

The front panel hangs on connectors, so the same board fits any case. The diode lowers
the NeoPixel's supply to about 4.3 V, so that the S3's 3.3 V data level is high enough
for it. It suits one LED at moderate brightness; a strip needs its own supply.

The I2C pull-ups on the board join those on the OLED and BH1750 modules. If the bus
misbehaves, remove the board's pair.

## Layout

- 4 layers: signals and parts / solid GND / power / signals. All SMD parts on top
  (one-sided assembly is cheaper). About 100 × 60 mm.
- One unbroken GND plane under everything, no split between analog and digital. Separate
  them by placement: radios and buck on one side, DAC, ADC, LDO and jacks on the other.
- Modules at opposite corners, antennas pointing outwards and past the board edge if
  possible. No copper on any layer under an antenna, and none within 15 mm around it.
  Keep the audio jacks and their cables away from them. The case must be plastic there.
- Buck: input capacitor, chip and inductor tight together, small switch node, at the far
  end from the ADC.
- DAC: charge-pump capacitors (pins 1–5) right at the pins; nothing noisy under OUTL/OUTR.
- USB D+/D− as a short 90 Ω pair; USBLC6 next to the connector.
- I2S clocks over solid ground, away from line-in.
- Test pads for 5 V, 3V3, 3V3A, 5VA, I2S, I2C and all of the ESP32's programming pins.

## Main parts

JLCPCB, 2026-12-22, price each for one. "Basic" parts have no setup fee, each
"extended" type costs about $3 per order.

| Part | LCSC | Price | Stock | Type |
| --- | --- | --- | --- | --- |
| ESP32-S3-WROOM-1-N16R8 | C2913202 | $5.42 | 16,510 | extended |
| ESP32-WROOM-32E-N4 | C701341 | $3.74 | 33,965 | extended |
| PCM5102APWR (preferred) | C107671 | $1.68 | **0** | extended |
| PCM5100APWR (drop-in) | C131154 | $1.80 | 533 | extended |
| PCM1808PWR | C55513 | $0.63 | 41,167 | extended |
| TLV62569DBVR | C141836 | $0.08 | 540,751 | extended |
| LP5907MFX-3.3/NOPB | C80670 | $0.16 | 32,621 | extended |
| 2.2 µH SWPA4030S2R2MT | C36409 | $0.06 | 11,463 | extended |
| USB-C, footprint `USB_C_Receptacle_GCT_USB4110` (as on ir_hub V3 and esp_click) | C5143397 | $1.38 | 13,203 | extended |
| USBLC6-2SC6 | C7519 | $0.16 | 32,773 | extended |
| Polyfuse SMD1812P200TF | C21010 | $0.10 | 3,288 | extended |
| JST SH 4-pin | C160390 | $0.28 | 5,220 | extended |
| 2.2 nF C0G | C33353 | $0.09 | 5,123 | extended |
| 220 pF C0G | C27675 | $0.01 | 52,022 | extended |
| Buttons TS-1187A-B-A-B | C318884 | $0.02 | 628,894 | basic |
| Bead BLM18PG121SN1D | C14709 | $0.01 | 3,084,929 | basic |
| 1N4148W | C81598 | $0.01 | 2,856,667 | basic |
| TRRS jack PJ-320A (hand-soldered) | C2884926 | $0.14 | 7,828 | extended |

Basic passives (0603 unless noted): 0.1 µF C14663, 1 µF C15849, 2.2 µF C23630,
10 µF C19702, 22 µF C59461 (or 0805 C45783), 470 Ω C23179, 1 kΩ C21190, 2.2 kΩ C4190,
5.1 kΩ C23186, 10 kΩ C25804, 12 kΩ C22790, 22 kΩ C31850, 47 kΩ C25819, 100 kΩ C25803,
330 Ω C23138.

About $14 of parts per board. JLCPCB's Economic assembly adds about $50 per order
($8.18 setup, $1.53 stencil, about $3 for each of 13 extended types), however many boards
are assembled. The bare boards, shipping and import duty come on top. Assemble two and
keep three bare until the first one works.

## Before ordering

1. Line-in on a PCM1808 module: S3 I2S0 full duplex with the ADC on GPIO 18 and 39.
2. Bluetooth on a classic ESP32 devkit: A2DP sink, I2S link into the S3's I2S1 as slave.
3. The UART link, including the S3 flashing the ESP32 through EN and GPIO 0.
4. Aria-to-Aria sync over Wi-Fi with Bluetooth running at the same time.
5. Touch through the real case: bare copper pads or TTP224.
6. Check every footprint against its datasheet, print the board 1:1 and lay the parts on it.
