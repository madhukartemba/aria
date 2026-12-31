# Aria: notes for agents

Aria is a network speaker: an ESP32-S3 (Edgehax S3-PRO, N16R8: 16 MB flash, 8 MB octal
PSRAM) driving a PCM5102 I2S DAC. It plays AirPlay 1, DLNA/UPnP, raw PCM over TCP and
USB audio, and has a web app with first-time Wi-Fi setup. The README covers what users
see; this file covers how the code fits together and how to work on it.

The repository is public: never commit Wi-Fi credentials, tokens, IP addresses of a
real network or anything else personal.

## Layout

| Path | What |
|---|---|
| `firmware/` | ESP-IDF v6.1 project (`project(aria)`, image `build/aria.bin`) |
| `firmware/main/` | All application code (one component) |
| `firmware/main/sounds/` | `chime.raw`, the welcome chime (embedded); regenerate it with `make_chime.py` (plain Python, `make_chime.py preview.wav` also writes a WAV to listen to) |
| `firmware/main/web/` | Web app embedded into the image (`EMBED_FILES`): `all.html` (all speakers) and `index.html` (one speaker, and the setup), each with HTML, CSS and JS in one file, manifest and icons; `make_icons.py` regenerates the PNGs, the app's too |
| `firmware/test/eq_test.c` | PC test of the equalizer (build command at the top): response, noise, clicks, stability. Run it after any change to `eq_dsp.c` |
| `firmware/test/screen_preview.c`, `.py` | Runs the display's screens on a PC, checks them and makes a GIF. Run it after any change in `main/screen/` |
| `firmware/test/home_test.c` | PC simulation of who answers to `aria.local`. Run it after any change to `home_core.c` |
| `firmware/test/update_test.c` | PC test of versions, releases and when speakers update themselves. Run it after any change to `update_core.c` |
| `firmware/test/touch_test.c` | PC test of the touch gestures. Run it after any change to `touch_gesture.c`, for both chips (`-DCONFIG_IDF_TARGET_ESP32S31=1`). "Ten minutes without a finger" fails with some random numbers (on a Mac with the default ones), since before the S31 |
| `firmware/test/run_all.py` | Runs all the tests on a PC, several at a time: a minute and a half. Names as arguments choose some |
| `firmware/test/bluetooth_test.py`, `.c`, `bluetooth_sim.h` | Runs the real `bluetooth.c`, `bt_send.c` and `bt_codec.c` with made-up phones, headphones and a made-up Bluetooth stack, in made-up time, also with everything pressed in any order. `--radio`: with the ESP32 of `hardware/s3-modules` as the radio, which also crashes, is missing or gets a new program. Run both after any change to these files. Cannot say anything about radio, codecs or how it sounds |
| `firmware/test/ambient_test.c`, `noise_test.c`, `knob_test.c`, `bt_feed_test.c` | PC tests of what `ambient.h` learns, of the volume that follows the noise (`noise.h`), of the knob (`knob_turn.h`) and of the change of rate for headphones (`bt_feed.h`) |
| `firmware/test/halve_test.c` | PC test of the filter that halves the rate of 88.2 and 96 kHz music (`halve.h`) |
| `firmware/radio/` | Program of the ESP32 on `hardware/s3-modules/`: only Espressif's Bluetooth controller behind a UART. Built and packed (`pack.py`) into Aria's image by `-D ARIA_BOARD=modules` |
| `firmware/test/radio_test.py`, `.c` | Runs the real `radio_flash.c` (programs that ESP32) against a made-up loader, and `hci_h4.h`. Run it after any change to these |
| `firmware/test/touch_row_test.c` | PC test of the gestures on a TTP224 (`touch_row.h`) |
| `firmware/test/board-modules/` | Test program for a freshly soldered `hardware/s3-modules` board; `check_pins.py` as below |
| `firmware/test/board/` | Test program for a freshly soldered S31 board: finds bridges and open joints, tries every part, talks over USB-C. `board_check.c` tests its sums on a PC, `check_pins.py` compares its pins and the firmware's with `design.py`: run it after any change of pins |
| `firmware/test/sync_test.c` | PC simulation of two synchronized speakers. Run it after any change to `sync_core.c` |
| `firmware/test/linein/` | Test program for an S3 with a PCM1808 module and `run.py`, which loads it, measures the line-in's noise with Wi-Fi off and busy, and brings Aria back |
| `firmware/test/optical/` | Test program for an S3 with a red LED on GPIO 17: S/PDIF for an optical cable, to try the board's optical output; checks its own signal. `main/spdif.h` is the encoder, `spdif_check.c` its test on a PC |
| `firmware/test/group_test.py`, `group_sim.*` | Runs the real `audio.c`, `sync.c` and `group.c` as several speakers on a PC and compares what they play when (a minute; not on a busy computer: if even the leader has gaps, run the tests one at a time by name). Run it after any change to these files |
| `firmware/test/mac_speaker.py`, `mac_out.*` | Makes a Mac a speaker of a real Aria's group, heard on its built-in speakers and found by the app: `group_sim` with a sound output and the fake speaker's HTTP API |
| `firmware/test/codec_test.c` | PC test of the direct link's codec, also codes and compares files. Run it after any change to `link_codec.c`; see `docs/link.md` |
| `firmware/test/stretch_test.c` | PC test of the coded sound for speakers that are hard to reach. Run it after any change to `stretch.c` or `link_codec.c` |
| `firmware/test/line_quiet_test.c` | PC test of what counts as silence on the line-in. Run it after any change to `line_quiet.h` |
| `firmware/test/spdif_test.c` | PC test of the optical output's encoder. Run it after any change to `spdif.h` |
| `firmware/components/alac/` | Apple's ALAC decoder (Apache 2.0), vendored; bounds checks and a fast `lead()` added (marked `Aria`) |
| `firmware/components/usb_device_uac/` | Espressif's UAC2 device driver 1.3.2 (Apache 2.0), vendored with Aria changes (marked `Aria:`; list in its README) |
| `firmware/sdkconfig.defaults` | Checked-in config; `sdkconfig` itself is generated and git-ignored |
| `firmware/sdkconfig.secrets` | Git-ignored, optional: `CONFIG_ARIA_WIFI_SSID` / `CONFIG_ARIA_WIFI_PASSWORD` |
| `firmware/partitions.csv` | nvs, otadata, two 3 MB OTA app slots; `partitions.s31.csv` for the S31: 6 MB each, since Bluetooth needs more than 3 |
| `app/` | Phone app in Flutter, Android so far (see Phone app below) |
| `app/tool/phone_speaker_test.py` | PC test of the phone as a speaker: a made-up phone with a wrong clock, ten seconds |
| `app/tool/fake_speaker.py` | Fake Arias with the HTTP API, for the app and its tests, and the web app at `/`: try a change of `index.html` there, with `--local`. Change it together with `control.c` |
| `tools/release_app.sh` | Publishes the phone app: tests, builds, signs, checks, GitHub release. See `docs/app-release.md` |
| `tools/release_firmware.sh`, `tools/sign_firmware.py` | Publishes firmware, which speakers then install by themselves. Never publish `build/aria.bin`: it has the Wi-Fi password in it. See `docs/firmware-release.md` |
| `firmware/test/live_test.c` | PC simulation of the buffer for low-delay sound with a bad Wi-Fi. Run it after any change to `live_core.c` |
| `tools/live.py` | Sends silence or a tone with a low delay, as the app does, and shows delay and gaps |
| `tools/send.sh` | Streams a file, URL or tone to the TCP port with ffmpeg + nc |
| `tools/sync.py` | Leader for synchronized playback on several speakers (plain Python + ffmpeg), also its test tool |
| `docs/setup.md` | What to install on a new computer: ESP-IDF, audio tools, KiCad and Freerouting |
| `docs/wiring.md` | Wiring, DAC jumpers, the planned "full build" pin map |
| `docs/sync.md` | Playing in time on several Arias: how it works, protocol, measurements |
| `docs/s31.md` | Plan for a board with one ESP32-S31: findings, pins, risks, how to work on it |
| `docs/pcb.md` | Draft that became `hardware/s3/`: reasons for circuits and parts |
| `hardware/s3/` | The Aria board with the ESP32-S3 (called v1 until 2026-12-25), bare chips: KiCad files and the scripts that generate them |
| `hardware/s31/FIRST_POWER.md` | Soldering the first S31 board and switching it on, step by step |
| `hardware/s3-modules/` | Board for ready-made parts (S3-PRO, ESP32 devkit, PCM5102, PCM1808, GY-302, TTP224), through-hole only, with firmware of its own (above), and its 3D-printed case (`case/`: files to print, how to put it together, source, `tests/` for the fits of both cases). Routed on 2026-12-27 (`routing.ses`), not built; `./build.sh place` draws it without tracks, `./build.sh keep` with them, `./try.sh` looks for a new routing after a move. The case has sizes of its own: after a move in `design.py` change `case/source/` too |
| `hardware/s31/case/` | 3D-printed case for the S31 board: files to print, how to put it together, source |
| `hardware/s31/` | The smaller board with one ESP32-S31, same kind of scripts; routed on 2026-12-24; `./build.sh place` draws the placement without routing; `sim/run.sh` simulates crosstalk, supply, audio circuits, USB, heat, tolerances, static discharge and radio noise, and reads the factory files back; run it after a new routing |
| `website/` | The website https://aria.madhukartemba.in: static files on Cloudflare; how to change and deploy it is in its README |

## Build and flash

```bash
. ~/esp/esp-idf/export.sh        # ESP-IDF v6.1
cd firmware
idf.py build
curl --data-binary @build/aria.bin http://aria-1.local/ota   # OTA, the usual way; the speaker's own address
idf.py -p /dev/ttyUSB0 flash monitor                         # wired, "UART" port
```

- **For the ESP32-S31** (same source, own folder, so that the S3 build stays as it is):
  `idf.py --preview -B build-s31 -D SDKCONFIG=sdkconfig.s31 -D IDF_TARGET=esp32s31 build`.
  Its settings are in `sdkconfig.defaults.esp32s31` and in the `IDF_TARGET_ESP32S31` defaults of `Kconfig.projbuild`.
- **For the board with modules** (`hardware/s3-modules/`): `idf.py -B build-modules -D ARIA_BOARD=modules build`. Its settings are in `sdkconfig.defaults.modules` and in the
  `ARIA_BOARD_MODULES` defaults of `Kconfig.projbuild`, generated into `sdkconfig.modules`. It has 6 MB slots, so its first flash is a wired one.
  In a release its image is called `s3-modules` (`CONFIG_ARIA_BOARD`), so it never gets the one for the S3-PRO.
  Build for all three after a change. State: [docs/s31.md](docs/s31.md#firmware).
- After editing `sdkconfig.defaults` or `sdkconfig.secrets`, delete `sdkconfig` (and
  `build/` if options were renamed) so the new values are picked up.
- Managed components (`managed_components/`, git-ignored) are pinned by
  `firmware/main/idf_component.yml` and `firmware/dependencies.lock`; commit the lock.
- The board has two USB-C ports. **PROG** (native USB, GPIO 19/20) is the USB speaker
  while USB audio is enabled, so it is *not* a serial port then. **UART** (USB-serial
  chip on GPIO 43/44) carries the console and can always flash (BOOT + RST if needed).
  Turning USB audio off (`POST /api/usb?on=0`, then restart; deliberately not in the
  web app, since only developers need it) gives PROG back
  as USB serial/JTAG.
- Every OTA reboots the device and re-enumerates the USB speaker.

## Architecture

`main.c` starts, in order: NVS, `update_boot`, `name_init`, `leds_init`, `audio_init`, `display_start`, `senses_start`, `knob_start` (S31), `touch_start`, `usb_audio_start`
(works without Wi-Fi), `linein_start`, `mic_start` (S31), `net_init`, then `tcp_stream_start`, `bluetooth_start` (S31), `control_start` (web server), `update_start`,
`sync_start`, `group_start`, `airplay_start`, `dlna_start` and `leds_start`.

### Audio core (`audio.c`)

- One PSRAM stream buffer, s32 stereo (left-justified), plus a playback task that
  applies the equalizer and volume (Q30 gain in 64-bit, gliding over a chunk) and writes 32-bit slots to I2S (GPIO 4/5/6).
  Sources write their own format (`cfg.format`: `AUDIO_FMT_S16` for AirPlay and TCP,
  `S24_3LE` for USB, `S32` for DLNA); `audio_write` converts and keeps a partial frame
  for the next call. `cfg.bits` is the source resolution shown in `/status`. The I2S clock follows each
  session's sample rate (up to 96 kHz); the DAC soft-mute pin (XSMT, GPIO 48) fades
  around rate changes and idles the DAC.
- The playback task fills the DMA buffers itself (six of 240 frames; the I2S callback
  hands over each finished one), so it knows when every buffer will be heard. A session
  with `cfg.render` instead of `audio_write` gets that time, and `audio_trim_rate` changes
  the DAC clock by some ppm without a glitch (not with `i2s_channel_tune_rate`, which
  briefly runs the clock far too fast).
- The stream buffer is our own ring: a reset of FreeRTOS's clears all 3 MB with interrupts off.
- **Group:** with `audio_tap_enable()` playback goes through `read_line()`: it starts at a set time, 200 ms
  later than otherwise (more if a speaker has an output delay: `output_delay.c`, `fit_lead()` in `group.c`), and follows the source's clock with `audio_trim_rate` instead of
  `drift_correct`. A "line" is a stretch without a break; `audio_tap_get/read` give `group.c` the frames
  ahead of the output and their times. A source's real target level is `target_ms`, not its `prebuffer_ms`.
- **Direct** (line-in, `cfg.direct`): the audio task takes each of the ADC's buffers itself and puts it into the output buffer that is played next, instead of the last one of the
  queue. Possible because ADC and DAC share the clocks: `rx_start()` makes the ADC's buffers end 3.5 ms before the output's, and `next_direct()` keeps that order. 9 ms from input to
  output (`linein.delay_ms` in `/status`) instead of 53. If the task is too late, it counts an underrun and stays one buffer further behind until the session ends. With a group
  the source fills the stream buffer as usual (about 280 ms). `place_direct()` finds the output buffer.
  **Mixing** (NVS `device`/`line_mix`, `audio_mix()`): line-in is no session then. For every buffer of the output the audio task first adds one of the ADC's to the buffer
  played next (`mix_line()`), with an equalizer state of its own (`eq_process(1, ...)`), then fills the last one of the queue with what plays. In a group
  the ADC's sound gets a place in the line instead, 30 ms beyond the lead (`track_write()`), and `audio_tap_read()` and `read_line()` add the same samples, so all speakers play
  the same mix. A group needs a source to be sent anything: while nothing else plays, line-in becomes one (`cfg.yields`: what it cut off may go on at any time). The optical output then gets the buffer being played, since only that is complete. `/status` calls it source `linein` when nothing else plays.
  The task runs above lwIP's, which had taken up to 8 ms of its core.
- Two seconds after the last audio the DAC is muted, then the I2S clocks stop and the
  task sleeps; whatever gives it work calls `wake_output()`.
- **Sessions:** a source calls `audio_stream_begin(&cfg)` and gets an id. The newest
  session always wins; writes with a stale id are discarded, and a source should check
  `audio_stream_active(id)` to notice it was cut off. AirPlay and USB keep the id and
  begin again once `audio_stream_may_resume(id)` says so (last interrupted goes first). `audio_stream_end` plays out the
  buffer; `stop` drops it; `flush` re-prebuffers (seek); `pause` holds it.
- `audio_stream_cfg_t`: `prebuffer_ms`, `max_fill_ms` (writers block above this, which
  paces pull sources such as TCP), `drift_correct` (push sources with their own clock:
  the core holds the level near `prebuffer_ms` by dropping or repeating single frames),
  `sample_rate`, `format`, `bits`.
- At full volume with the EQ off, samples reach the DAC unchanged; the
  buffer costs 8 bytes per frame (3 MB for 4 s at 96 kHz).
- The welcome chime plays at startup unless turned off (NVS `audio`/`chime`, default
  `CONFIG_ARIA_BOOT_CHIME`; `POST /api/chime?on=`). It is queued like `audio_play_tone`,
  resampled from 44.1 kHz when the I2S clock is elsewhere, and cached per rate in PSRAM.
- A source sets the volume with `group_set_volume()` and `group_set_mute()` (`group.h`), not `audio_set_volume()`: they are for the whole group.
- `apply_sides()`: left, right or mono, before the equalizer. Left and right only while others play along (`audio_set_company()`, or a follower).
- Volume 0..100 is 0.5 dB per step (100 = 0 dB, 1 = -49.5 dB, 0 = off) and persists in NVS 2 s after the last change.

### Optical output (`optical.c`, `spdif.h`)

- What the DAC gets, after equalizer and volume, as S/PDIF on I2S1 (GPIO 17, and GPIO 40, the S3-PRO's orange LED): 128 bits per frame, so 32-bit slots at
  twice the rate. Same divider as I2S0, trims are copied, so both stay in step and `optical_write()` never waits. Off by default (NVS `device`/`optical`).
- Eight buffers of 240 frames are ten S/PDIF blocks: when nothing plays they go round and round with silence, without the CPU, and receivers stay locked.
- The buffers are in PSRAM (`big_buffers()`): 30 KB of internal RAM are never free with Bluetooth on, and it did not start. ESP-IDF's driver only knows internal RAM, so they are put into its own structures (`i2s_private.h`): look at
  that again with a new ESP-IDF. Read back from the pin (2026-12-31, 44.1 and 96 kHz, with a group, headphones and writes to the flash memory): no wrong bit. It takes 8 % of core 1, and nothing while there is
  silence, as when headphones play instead (`s_silent`).
- `optical_gaps` in `/status` must not grow while music plays. `test/spdif_test.c` checks the encoder on a PC.

### Equalizer (`eq.c`, `eq_dsp.c`)

- `eq_dsp.c` is plain C (no ESP-IDF). Design in double: analog-matched biquads (poles by
  impulse invariance, zeros fitted to the analog magnitude, refined by a small search);
  a cut is the exact inverse of the boost. Processing: direct form I, 32-bit data with
  4 bits (24 dB) of headroom, sums of nearly 64 bits, second-order noise shaping; error about
  -158 dBFS with ten bands. Changes ramp the coefficients over 20 ms; a band that is
  turned off moves its zeros onto its poles, rings out and is then dropped.
- Volume is applied after the EQ and before leaving the headroom format, so only what is
  too loud *after* the volume can clip (counted as `clipped`).
- `eq.c`: settings (NVS `audio`/`eq`, saved 2 s after a change), the text format
  (`eq.h`), redesign on a sample rate change, and hand-over to the audio task.
- `eq_biquad.S` is the inner loop for the S3, `loop_c()` in `eq_dsp.c` the same for all others: change them together. They give the same results, bit by
  bit (20000 random filters compared on the chip, overloads too); no test on a PC can see that, so compare again after a change.
- `load` in `GET /api/eq` is the EQ's share of core 1: about 2 % per band at 48 kHz.
- The web app draws the analog curve (`bandDb`); keep it in step with `prototype()`.

### Sources

| File | Source | Notes |
|---|---|---|
| `tcp_stream.c` | Raw s16le/44.1 kHz/stereo on TCP 7777 | Pull-paced; a new client takes over |
| `live.c`, `live_core.c` | A phone's sound with a low delay, UDP 7776 (`live_proto.h`) | 5 ms packets at 48 kHz, source name `phone`. `live_core.c` measures how far packets fall behind in each second and keeps enough for the second worst of the last 60 (60 ms at most), holds the level with `audio_trim_rate` (up to 1000 ppm), and leaves out or repeats sound in step with its waves where that is not enough. `held_phone_ms` and `held_wifi_ms` in `/status` say who was late in the last 10 s. `cfg.near` renders into the output buffer played next. Not in a group: the app then takes TCP. `live` in `/status`: `delay_ms` is estimated from the sender's `phone_ms`, half the round trip, buffer and output |
| `airplay.c`, `airplay_rtp.c` | AirPlay 1 (RAOP), RTSP 5000 | ALAC 44.1 kHz, RSA key exchange with `airport_express.der`, resend requests, fixed latency. An AirPlay 2 receiver (GPL-3.0) is on the experimental branch `airplay2`: it adds track info from Macs and multi-room. |
| `dlna.c`, `dlna_player.c`, `dlna_xml.h` | UPnP MediaRenderer on 49152 | SSDP, SOAP for AVTransport / RenderingControl / ConnectionManager, GENA events; the player streams HTTP(S) and decodes with `esp_audio_codec`; seek via HTTP Range |
| `sync.c`, `sync_core.c` | Follower of a leader that plays in time on several speakers, UDP 7778 | `docs/sync.md`; `/status` has `sync.error_us` |
| `group.c` | Not a source: the leader. Sends what this speaker plays to the others of its group, and gives the group to a follower that is played to | `docs/sync.md`, `sync_proto.h` |
| `stretch.c` | Not a source: 15 ms of a group's sound coded in one packet, for a speaker or phone whose Wi-Fi does not carry the original; `group.c` decides, `sync.c` turns it into normal packets again | `docs/sync.md`, point 12. Coding is on core 1 (`code_task()`), since core 0 has none to spare at 96 kHz. The codec's 8 KB in internal RAM are shared with low delay |
| `direct.c`, `link_codec.c` | Not a source: line-in and USB (`cfg.low`) straight to the group with a low delay, without the router, coded | `docs/link.md`. Never use `esp_now_send()`, it hangs Wi-Fi. Memory is only taken while it is on. The followers' decoder runs in the audio task |
| `linein.c` | Line-in: PCM1808 ADC | On I2S0 as well, full duplex, so ADC and DAC share the clocks and never drift. Starts on sound (above -50 dBFS), ends after 20 s of silence: below -66, or below -50 and as steady as noise (`line_quiet.h`); otherwise like USB. Plays without a stream buffer, see Direct below. Uses the rate the clock has, since the ADC starts over after a change. Off by default (NVS `device`/`line_in`); while on, the clocks do not stop when idle. The ADC's master clock is off above 48 kHz: at 96 kHz it breaks Wi-Fi (harmonics), so line-in cannot interrupt such music |
| `bluetooth.c` | Bluetooth receiver (A2DP, AAC and SBC), S31 and modules board | See below. Receiving works on an S3 with an ESP32 (2026-12-30) |
| `usb_audio.c` | USB Audio Class 2 speaker (`components/usb_device_uac`) | 44.1/48 kHz, 24-bit; see below |

USB specifics: the component's `output_cb` gets what arrived since the last call
(~1 ms) from its own task and must not block (meanwhile packets wait in TinyUSB's
~10 ms FIFO; `usb.lost` in `/status` counts the frames that did not fit and must not grow). Its task has priority 20: at 12 lwIP and
sending to a group kept it waiting, which lost sound on all speakers of the group. The host picks 44.1 or 48 kHz; a change restarts the session at the new
rate. Higher rates at 24-bit do not fit the S3's 1 KB USB FIFO. `usb_audio.c` sets the
feedback endpoint from the averaged buffer level (target `prebuffer_ms`, ±0.5%), so
the host follows the DAC clock and `drift_*` stay flat; the feedback format (10.14
for macOS, 16.16 otherwise) follows a host OS guess from the descriptor request order,
shown as `usb.host` in `/status`. The session starts on sound,
ends 300 ms after packets stop or after 5 s of silence. While another source is playing,
sound must last 3 s to take over, so notifications do not interrupt music. Host volume and mute are applied only while USB
is playing. The USB serial number is set to the MAC by patching the component's
`string_desc_arr` before init. With USB audio off, the code clears
`RTC_CNTL_SW_HW_USB_PHY_SEL`, because the PHY selection survives a software restart.

### Bluetooth (`bluetooth.c`, `bt_send.c`, `bt_codec.c`, `bt_radio.c`; S31, or an S3 with an ESP32)

Receiving was first tried on 2026-12-30, on an S3-PRO with an ESP32 devkit on loose wires: a phone and a PC, AAC. Sending since 2026-12-31: AirPods and a Xiaomi speaker, also with a group. The S31 was never tried. One direction at a time, since ESP-IDF runs only one: a phone plays here, or Aria sends what it plays to headphones.

- Espressif's Bluedroid with Classic Bluetooth only. Off by default (NVS `device`/`bluetooth`, direction `bt_send`); it starts after Wi-Fi has joined, or 45 s after the start, and is
  taken down completely when turned off or round. Before the controller starts, Wi-Fi must be allowed to pause (`net_share_antenna()`), or the Wi-Fi driver ends the program.
- **Whoever chooses something should not have to prepare anything:** `bluetooth_connect()`, `_search()`, `_pair()` and `_disconnect()` turn Bluetooth on and round by themselves, from any state.
  Such a wish survives the restart of the stack.
- Who may connect: with "no buttons, no display" the stack says yes to any phone that knows the address. So `on_gap()` removes the pairing of a phone that comes while pairing is
  closed, and `on_a2dp()` disconnects one that is not in `s_known`. Without a paired phone Aria does not answer at all. Pairing is open for three minutes, one phone at a time. When sending, only
  chosen headphones get in.
- Receiving: sessions like USB's. They start on sound, and only 3 s of it interrupt another source, unless the phone says that it plays music. Volume only while it plays.
- AVRCP both ways: Aria asks for song, position and state, and sends play, pause, next and previous; the phone sets the volume and hears of changes made elsewhere. Headphones' buttons go to `transport.c`.
- Sending (`bt_send.c`): the audio task hands over what the DAC gets (`bt_send_write()`), `bt_feed.h` keeps 60 ms of it and follows the DAC's clock to the encoder's 44.1 kHz. The DAC is
  silent meanwhile, as is the optical output, unless "here as well" (NVS `bt_here`): its DMA buffers get zeros and their twins in PSRAM the sound (`sound_of()` in `audio.c`), since many DACs have the mute
  pin tied to "on". When headphones get lost, the music is paused *before* the DAC sounds again. Each remembered device has a volume of its own (in `bt_sinks`; the first time at most 40, a speaker 70);
  the room's waits in NVS (`bt_room`), so that a power cut does not lose it. Remembered headphones (`bt_sinks`) are called at once when there is sound, then once a minute at most.
- One volume, not two (`share_volume()`): headphones that know AVRCP's absolute volume get the slider's value and the sound at its full level (`audio_volume_elsewhere()`), but only once they have confirmed it
  and only while the DAC is silent. Their buttons move the slider. All others, and "here as well", get the sound as loud as it should be.
- The encoder runs on core 1, about a quarter of it for SBC with the clock conversion (`bt_feed.h`: 16 bits, eight taps at a time with the S3's vector instructions, else 45 %): beside Wi-Fi, Bluedroid and a group on core 0 it
  left nothing for the display. Its task is above `group_code`: headphones have 60 ms of sound in reserve, a group 200, and the other way round there were gaps.
- Music above 48 kHz has no room beside that (150 % of the core with a ten-band equalizer and a group), so `dlna_player.c` halves its rate (`halve.h`) while headphones are connected, for the group as well.
  What is left (2026-12-31): 96 kHz FLAC with a group *and* headphones. Decoding and halving take over half of core 0, a quarter too much beside the group, and the music stops for a moment every few seconds. Without the group,
  or up to 48 kHz with everything at once (ten bands, group, coded sound), nothing is lost, with 11 % of core 1 to spare.
- Bluedroid crashes if A2DP goes down with a connection, or one being made: `hang_up()` ends it first and waits.
- Codecs (`bt_codec.c`): it receives AAC, or SBC from what does not know it, and sends SBC only, with `esp_audio_codec` through Bluedroid's external codec path (`CONFIG_BT_A2DP_USE_EXTERNAL_CODEC`). One task does both directions.
  Sending AAC was tried (2026-12-31, AirPods and a group): 55 % of a core and more, 15 KB more internal RAM, and its frames have all sizes, so that some did not fit into a packet and were lost, a cut each time,
  even at 167 kbit/s. SBC has 327 kbit/s and lost nothing. LC3 and Auracast are Bluetooth LE Audio, another stack.
- `bluetooth_task` does all that takes long; the stack's callbacks only set flags or take `s_lock` for a moment.

- `GET /api/tasks` holds up everything for some milliseconds, enough to restart a group that plays: call it seldom while listening for cuts.

- **The radio** (`bt_radio.c`) is the S31's own, or with `CONFIG_ARIA_RADIO` an ESP32 that runs nothing but the controller (`radio/`). Bluedroid then runs on the S3 without a controller and talks HCI (H4, `hci_h4.h`)
  over UART1 with flow control. `bluetooth.c` only calls `bt_radio_*`, from its own task.
  - No ESP32 (no pull-up at its EN): `bluetooth_there()` is false, the task does not start, and nothing in `/status`, web app or phone app mentions Bluetooth. Off: the ESP32 is held in reset.
  - At its start the ESP32 says `aria-radio <version>` once on its TX2. No word or another version (`radio_proto.h`; raise it with every change of `radio/`): `radio_flash.c` writes the program from this image through the
    loader in its ROM, once per start of Aria. It stays at 115200 baud: the ROM's other rates drift with the crystal. `note` in `/status` has a sentence for people.
  - Lost (a second hello, nonsense, or it takes nothing for a second): the stack is told that all connections ended (`h4_links_end()`), or it would wait for them and crash while it is taken down; the music for headphones is paused, the ESP32 restarted, the stack taken down and up again. Two seconds on real parts. To try it: restart the ESP32 over its USB port while music plays. What somebody chose meanwhile is kept. Bluedroid's own
    shutdown needs up to ten seconds with a connection open. If the radio dies during the stack's start, Bluedroid waits forever: Bluetooth stays "starting" until Aria restarts.
  - The S3 fetches bytes from its UART at 60 (`FETCH_AT`), so that the ESP32 hardly ever has to wait. When it had to at every 100, the last byte of packets of 100n + 1 bytes came wrong
    one time in five: short holes in a phone's AAC, whose pieces have all lengths, and none with a PC, whose are all the same. `l2ping -s` with every length finds such things.
  - `check_wait_line()` tries at every start whether the ESP32 waits when RTS says so. Without that wire (it was on GPIO 21 instead of 26) music played, but bytes got lost and the link broke every 2 to 3 minutes;
    with it 16 minutes of AAC had no loss at all.
  - Every time the Wi-Fi's channel changes, the ESP32 is told which frequencies to leave to it (`afh_channels()`).

### Senses (`senses.c`, `ambient.h`), microphone (`mic.c`, `noise.h`) and lights (`leds.c`, `leds_rgb.c`, `leds_pixels.c`)

- `i2c_bus.c` opens the I2C bus for display and light sensor, SDA and SCL either way round. A VEML7700 (0x10) or BH1750 (0x23) is used on any board that has one.
- `ambient.h` is a curve from lux to brightness, for the display and the lights, darker more slowly than brighter. `CONFIG_ARIA_LIGHT_SHARE` makes up for a case that lets in less light (29 % for `hardware/s3-modules/case`). **It learns:** moving the slider says how bright it should be in *this* light, and
  bends the curve there and a little around it (NVS `device`/`bright_curve`, saved 2 s after the last change). `POST /api/display?forget=1` goes back to the first curve, `?auto=0` turns it off (`auto_bright`).
- The microphone (`CONFIG_ARIA_MIC`) is off unless something needs it, and its light is on whenever it runs. Only levels: no sound is kept or sent. `noise.h` tells the room's noise from Aria's own music by how
  the level at the microphone goes with what is played, and lifts the volume by half of what the room got louder, 8 dB at most, 0.4 dB a second (NVS `room_noise`, off by default). `POST /api/mic?check=1` plays
  a tone and listens for it.
- `CONFIG_ARIA_PLUGS` (S31 board): plugs in the sockets, the 5 V supply and what the USB-C source offers (`plugs` and `supply` in `/status`). Without a plug line-in counts as silent.
- `CONFIG_ARIA_RGB_LIGHTS` (S31 board): white says that all is well, only what needs somebody has a colour; the table is at the top of `leds_rgb.c`. ESP-IDF's driver reaches 8 of the chip's 16
  PWM channels, so the power light's green and blue share one, and the microphone's light borrows the power light's. 78 kHz, far above hearing.
- `CONFIG_ARIA_PIXELS` (modules board): three NeoPixels on GPIO 41 with the same colours: network, source, Bluetooth. The table is at the top of `leds_pixels.c`. All 72 bits fit into the RMT's memory, so no late interrupt can
  spoil them, and they are sent only when something changes. The strip is fed from its right end: the first pixel is the right one. Never tried on real ones.

### Transport controls (`transport.c`)

`transport_get()` / `transport_command()` act on the current source, or the last one while
it can still resume. DLNA reuses `avt_action()`, so UPnP controllers get the events.
AirPlay uses DACP: a GET to `/ctrl-int/1/<cmd>` on the sender's `_dacp._tcp` service with
its `Active-Remote` token; the port lookup takes 3 s, so it runs when a session starts. USB
presses HID consumer keys (a third interface in the vendored driver; bump `bcdDevice` when
changing interfaces). "Playing" for AirPlay and USB means sound within the last 1.5 s,
since senders may keep streaming silence while paused.

### Sleep timer (`sleep.c`)

`sleep_set(minutes)`; `sleep_s` in `/status` is the time left. The last 30 s fade with `audio_set_fade` (not the volume
setting, which stays), then it pauses through `transport.c`; a source that cannot be paused is muted until it ends. In a
group the others get the audio already faded (`fade()` in `group.c`); if another one leads, the time left goes there (`sleep_set_s()`).

### Display (`display.c`, `screen/`)

- 0.91" OLED (SSD1306, 128x32, I2C 0x3C, GPIO 15/16, found either way round); without one nothing of this runs.
- `screen/screen.c` is plain C without ESP-IDF: `screen_render(state, time)` picks the screen (start animation, home,
  setup, track, source, volume, update), draws it and does slides and switching off (60 s without sound; it does not dim before, brightness is `senses.c`'s).
  A picture is 128 columns of 32 bits. After any change run `test/screen_preview.c`, look at `test/screen_preview.py`'s GIF.
- `screen/spectrum.c`: FFT for the level bars, from `audio_scope_read()`, a copy of the samples before the volume.
- `screen/fonts.h` is made by `screen/make_fonts.py` (Outfit, with Inter for Greek and Cyrillic). No other scripts: a title in
  one of them gives way to the source's name.
- `display.c` sends the changed rectangle only. 400 kHz I2C allows a full picture every 12 ms; it runs at 62 per second while
  something moves (about 5 ms each while playing), else at 10. Task priority 1 on core 0, stack in PSRAM.
- Mounted upside down (NVS `device`/`disp_turned`, `POST /api/display?turned=1`; the first setting is `CONFIG_ARIA_DISPLAY_TURNED`, on for the S31 and modules boards, whose cases hold the display that way): `screen_turn()` turns the finished picture just before it is sent.

### Knob (`knob.c`, `knob_turn.h`, S31 only)

- Optional, on the board's wire holes: an EC11 with push switch. Turning = volume, faster = more; pressing once, twice, three times = play/pause, next, previous; held for 1.5 s = a phone can be paired.
- The pulse counter follows the contacts; a task looks at it every 10 ms and counts from one rest of the knob to the next, so that lost edges do no harm. Turned the wrong way round: swap A and B.
- `controls.c` does what touch points and knob ask for, without making them wait.

### Touch (`touch.c`, `touch_gesture.c`, `touch_row.c`)

- **With a TTP224** (`CONFIG_ARIA_TOUCH_ROW`, modules board) only `touch_row.c` runs: four outputs that say on or off. `touch_row.h`: tap anywhere = play/pause, swipe over three pads = previous/next, hold = the volume
  moves, up on the right half, down on the left. On by default, since unused pins are held low. "Turned" (NVS `touch_turned`, `?turned=1`) swaps left and right. The rest of this section is about bare pads.

- `CONFIG_ARIA_TOUCH`. Both chips; on the S31 (touch sensor version 3) it was never tried. Where the pads are: `PAD_X`, `PAD_Y` in `touch_gesture.h`; `/touch` draws them from what the speaker sends.
- Six pads in a cross on the S3's touch inputs (order as seen from the front: GPIO 8, 7, 2, 1 from left to right, 14 behind, 3 in front). Tap = play/pause,
  swipe left/right = previous/next, up/down = volume by 5, hold and slide = volume. Off by default (NVS `device`/`touch`): open pins pick up all sorts of things.
- `touch_gesture.c` is plain C: `pad_*` turns raw readings into strengths (threshold = 1), `gesture_feed()` those into gestures. After any change run
  `test/touch_test.c`: simulated fingers, with the interference measured on the board.
- `http://aria.local/touch` shows the readings live; "Only try" (`POST /api/touch?dry=1`) recognizes gestures without acting on them.
- Measured on the S3-PRO with bare pins: 0.01 % noise in silence. While playing, single readings are off by up to 3 %: GPIO 7 beside the I2S data (GPIO 6),
  GPIO 8 while the display is written. GPIO 3 shifts by 0.45 % while the I2S clocks run. Hence the middle of 15 readings and learning the resting levels
  anew when the clocks start or stop. GPIO 7 stays the worst (0.3 % after the filter, 0.01 % with the I2S lines elsewhere).

### Networking and control

- `net.c`: Wi-Fi station with credentials from NVS (`wifi`/`ssid`,`pass`) or Kconfig.
  It never stops trying to connect. After five minutes offline (at once without credentials) it opens an open AP `Aria-Setup-XXXX` (APSTA) with a captive DNS
  (`captive.c`) and the web app's setup wizard; it closes 60 s after connecting.
  `net_set_wifi` tries a new network and reverts to the previous one on failure, saving
  only on success. mDNS: `<hostname>.local`, where the hostname follows the speaker's name
  (`hostname_from()`: "Living Room" is `living-room.local`), `_aria._tcp` (TCP port) and `_http._tcp`.
- `home.c`, `home_core.c`: `aria.local` (`CONFIG_ARIA_HOSTNAME`), the address all speakers share, and the list for `GET /api/speakers`. Speakers find each other with mDNS
  after joining the network and then hardly ever, since its packets go to everything on the Wi-Fi. From then on
  each tells the others every 4 s that it is there (UDP 7779, `hello_t`), and one that went quiet is asked. To and from speakers that play in a group it is once a minute
  (`HELLO_PLAYS`): with a speaker behind a repeater, 40 pairs of 24 s had a median of 9 lost packets with a hello every 4 s and 2 without. So a holder that loses its power while
  a group plays is replaced after up to a minute and a half. `home_step()` picks who answers to the name: good reception first, then
  one that does not lead a group, then the lower ID; it changes only when the holder is gone (8 s measured) or says goodbye before a restart (1 s).
  After any change run `test/home_test.c`. The answer comes from the mDNS library (a delegated host name), which does not announce it: `announce_cb()` does, or
  computers would keep a dead speaker's address for two minutes. The library also hides others' answers for a name it has ever had, and the name is never removed, only
  left without an address. No speaker may have `aria` as its own host name (`hostname_from()` adds the end of the ID).
- **One website for all speakers**: every speaker has all of it, since any may host it. `/` is `web/all.html` (`root_get()`; a speaker's own `.local` name is forwarded to
  `aria.local`), `/speaker#ID` is `web/index.html` for that speaker, and without a Wi-Fi network `/` is `index.html` as the setup. The pages talk to every speaker directly, by IP:
  `any_request()` allows that for pages from `*.local` and private addresses only, so an open page does not mind when its host goes away. The grouping in `all.html` is the
  app's (`regroup()`, `startGroup()`): change them together. Try it with `app/tool/fake_speaker.py --local` at `http://localhost:8081/`.
- **Groups**: there can be several at once (two of two, or one of three and one alone), a speaker is in one at most. In each one speaker leads: it gets
  the music and sends it to the others. Only the firmware and the code that groups know which: it changes by itself to the one that is played to
  (`docs/sync.md`), so neither the website nor the app may name it or behave differently because of it. Hence, in `all.html` and `speakers.dart` alike:
  - A group is one card, named after its speakers in alphabetical order; it stays the same card, unfolded or not, when another one leads.
  - If a speaker that leads goes to another group or is taken out, the others stay together under a new one (`stayTogether()`).
  - If only the speaker that joins has music, that goes on on all of them, so it leads (`lead()`, `Speakers.join()`). While music comes in at a speaker it cannot be
    taken out, since the music would go with it: the tick says so.
  - Speakers are picked up and put on another card, or on the place at the lower edge to leave (`ui/pick_up.dart`, `grab()` in `all.html`): the same rules and words in
    both, with Undo. With a finger it takes a hold, since moving at once scrolls; held without moving, the app shows the speaker's menu. Everything it does the ticks can do too.
  - What is set for a group belongs to the group, not to a speaker, and its controls are on the group's card (`GroupControls`, `makeOpts()`): low delay, sleep timer,
    stereo pair (two speakers), separate. It must survive another one leading: every follower learns and keeps low delay from HELLO (`group_note_low_delay()`), the
    sleep timer moves along in LEAD. Low delay is filled only while it works (line-in or USB plays and `direct`); otherwise it is
    outlined, with "ready" or "waiting" (not all speakers reach each other directly).
  - A card's info line (`soundOf()`, `sound()`) is from `/status`: `kbps` is the music as it comes in (AirPlay and DLNA coded), `heard_ms` the delay of line-in, USB
    and a phone's sound. In a group that is measured (`measure_delay()` in `group.c`): when new sound has come in, the time until its end is heard.
    "compressed for Kitchen" is a member with `coded`: its Wi-Fi is weak right now.
  - Status answers are of different ages. Two speakers that follow or lead each other are one group in which the lead has just changed (`together()`, `leaderOf()`).
- `update.c`, `update_core.c`: new firmware from the internet, by itself or with "Update now": [docs/firmware-release.md](docs/firmware-release.md) has the rules. The download
  runs in a task of its own with its stack in PSRAM, since 8 KB of internal RAM in one piece are not there with Bluetooth on; what touches the flash memory `control_run()` hands to the web server's task, whose stack is in internal RAM. TLS takes its 40 KB from PSRAM. `update` in `/status` is what lists
  need, `/api/update` has the rest. The card for all speakers is `drawNews()` in `all.html` and `ui/firmware_card.dart` in the app: the same words in both.
- `saved_groups.c`: the list of saved groups, the same on every speaker. Speakers do not talk to each other about it: the page and the app read all lists, take the newest
  (highest `rev`, then the greater text) and write it to those that are behind.
- `name.c`: the fixed ID (`name_id`, the MAC; in `/status`, mDNS TXT) and the speaker name in NVS (`device`/`name`); `name_set` pushes it live to mDNS,
  AirPlay and DLNA (SSDP byebye + alive).
- `control.c`: HTTP server on port 80: the web app and assets, `GET /status` (JSON
  with everything the UI shows), `/volume?level=`, `/mute?on=`, `/tone`, `GET|POST
  /name`, `GET /api/wifi/scan`, `POST /api/wifi`, `POST /api/usb?on=`, `POST /api/chime?on=`, `POST /api/linein?on=` and `?mix=`, `POST /api/optical?on=`, `POST /api/delay?ms=`, `POST /api/limit?volume=`, `POST /api/channel?play=`, `POST /api/display?brightness=`, `?auto=`, `?turned=` and `?forget=1`,
  `GET /api/bluetooth` (headphones it remembers or found), `POST /api/bluetooth?on=`, `?pair=`, `?search=1`, `?connect=<id>` or `none`, `?sends=`, `?here=` and `?forget=1`, `POST /api/mic?follow=` and `?check=1` (S31 only), `GET|POST /api/touch`,
  `GET|POST /api/eq`, `GET|POST /api/group`, `GET /api/speakers`, `GET|POST /api/groups`, `GET /api/update`, `POST /api/update?cmd=check`, `?cmd=install` and `?auto=`, `POST /api/control?cmd=`, `POST /api/sleep?minutes=`,
  `POST /api/reboot`, `POST /api/reset` (erases NVS), `POST /ota`. While the setup AP is up,
  unknown URLs redirect to the setup page.
- NVS namespaces: `audio` (volume, limit, chime, eq), `device` (name, usb_audio, brightness, delay_ms, channel, auto_bright, bright_curve, disp_turned, bluetooth, bt_send, bt_sinks, bt_here, bt_room, room_noise, line_in, line_mix, optical, touch, touch_turned), `bt_config.conf` (Bluedroid's paired phones), `wifi` (ssid, pass),
  `group` (members, saved), `update` (auto, habits, trial, failed).

## Phone app (`app/`)

- `lib/api/`: the HTTP API without any UI (`client.dart`, `status.dart`, `eq.dart`; `Band.db` is the web app's `bandDb`).
  One connection per speaker, since the firmware answers one request at a time.
- `discovery.dart`: `_aria._tcp` tells what is an Aria, `_http._tcp` under the same name the port. `speakers.dart`: the
  list and polling (1 s for the speaker on screen, 3 s for the others, nothing in the
  background). A speaker is recognized by its `id` from `/status`; with older firmware by address, then by name.
- Groups: `Speakers.regroup()` first makes other leaders give up the speakers it wants, since one speaker cannot follow two.
  `leaderOf()` matches `sync.leader` with the addresses in the list, `together()` are all of a group. `ui/together.dart` has what the list and the page of a group share:
  `Volumes` (of all, then of each, with a mute button), `GroupControls` (what is set for the group) and `Together` (who plays along, this phone). The rules are under Groups above; this phone's `leader` moves along (`_followPhone()`).
  Saved groups (`saved_group.dart`, `ui/saved_groups.dart`, `Speakers.startGroup()`) hold speaker IDs. The speakers keep them (`Speakers.syncGroups()`); the preferences have the last list and what no speaker has yet.
  The fakes really group; as they share one address, theirs has the port as well (`10.0.2.2:8081`).
- `speaker.dart`: one speaker; `Dragged` sends the newest value of a slider and hides older answers.
- `ui/play_on_page.dart`: this speaker or headphones, like "Play on" in the web app. It looks around by itself, but not when that would cut off a phone, and leaves everything as it was when nothing is
  chosen. Keep both in step.
- `phone_speaker.dart` + `PhoneSpeaker.kt`, `PhoneSpeakerService.kt`, `cpp/`: this phone as a member of a group. It is the firmware's
  own `sync.c` and `sync_core.c` (and `stretch.c`, `link_codec.c`) with `cpp/phone_speaker.c` (AAudio, resampling instead of a trimmed DAC clock) in the place of
  `audio.c`; run `app/tool/phone_speaker_test.py` after any change to these. With an Aria on the phone's USB port it plays on the phone's own
  speaker, else the Aria would get back what it sends. It takes no audio focus, which would pause the app whose music is played.
  The leader forgets the phone only when the app tells it (`Speakers.phoneLeaves`, at the latest when the app is opened again).
- `updater.dart` + `Updater.kt`, `ui/update_sheet.dart`: finds newer releases and installs them; `docs/app-release.md`. Only app releases may be
  "latest" on GitHub.
- No media session or notification for the speaker, on purpose: it took over the phone's volume keys and showed a second player.
- `phone_sound.dart` + `PhoneSound.kt`, `PhoneSoundService.kt`: what other apps play, captured (`AudioPlaybackCapture`) and sent to
  the TCP port, or with "Low delay" as UDP packets to `live.c`; without an answer in 1.5 s, or with a group, it goes on over TCP by itself. Of its delay about 80 ms are Android's (`phone_ms` in `/status`): the capture keeps a queue 59 ms full on purpose (`MonoPipe`'s setpoint in the remote submix), at every rate, and a new recording only empties it for some seconds. Never add a virtual display: Android 15 and newer stop the capture at the lock screen if there is one. The captured
  level does not depend on the phone's volume, which is 0 meanwhile. Its notification has the speaker's volume, or in a group that of all of them, as `GroupVolume` in `ui/widgets.dart` does it (`SpeakerVolume.kt`): a bar to tap on
  and two buttons, since Android gives a slider only to media sessions, see above. `fake_speaker.py --stream FILE` keeps what arrives.
- `setup_wifi.dart` + `SetupWifi.kt`: joins `Aria-Setup-XXXX` for the app only and binds its sockets to it.
- Black and white like the display, light and dark (`ui/theme.dart`); keep it in step with the web app's variables. Only errors have a colour.
- Aria's sign is the lettering of the display's start screen (`draw_boot()`): `ui/lettering.dart`, the same path in `index.html`,
  `icon.svg` and the app's drawables, and `make_icons.py`. Change them together. Inside the apps the picture is the level bars
  (`_Bars` in `ui/widgets.dart`, `.art` in `index.html`).
- What takes longer than a moment shows a ring where it was pressed, until the status says that it has happened: `Speaker.doing`, `Waiting` and `Turning` in the app,
  the class `wait` in both web pages. Sliders and switches move at once and do without in the app.
- Animations: `ui/intro.dart` (the start; Android's own start screen is left empty for it) and
  `Swap`, `Room`, `Appear`, `SpeakerBadge` in `ui/widgets.dart`. Respect `MediaQuery.disableAnimationsOf`.
- Checks: `cd app && flutter analyze && flutter test` (needs `python3`, runs the fake speaker).
- By hand: `app/tool/fake_speaker.py`, then `flutter run`. The emulator sees the home network's mDNS, so **real speakers
  show up next to the fakes: do not touch them**. Setup screens: `fake_speaker.py --local --port 8084 Aria=setup` and
  `flutter run --dart-define=ARIA_SETUP=10.0.2.2:8084`.
- Never announce another device under a real speaker's name: the speaker then calls itself `Aria-2` in mDNS until it restarts.

## Conventions

- C in the ESP-IDF style already used: 4-space indent, `static` for file-local state,
  `s_` prefix for statics, `ESP_LOGx` with a per-file `TAG`, short comments that say
  why. Keep files focused; a new feature usually gets its own `name.c`/`name.h` and an
  entry in `main/CMakeLists.txt`.
- Config options live in `main/Kconfig.projbuild` under the "Aria" menu with the
  `ARIA_` prefix.
- User-facing names: the product is "Aria"; DLNA/HTTP identify as `Aria/1.0`.
- The web app is plain HTML/CSS/JS with no build step and no external requests (it must
  work on the setup AP without internet). Keep it two files and small; it ships inside
  the firmware image.
- Update `README.md` (user-facing) and `docs/wiring.md` (hardware) with any change
  they describe.

## Testing on a real speaker

- Check `GET /status` first: if `source` is not empty, someone is listening, and a test
  will cut them off.
- Note the volume before testing and put it back afterwards (`/volume?level=N`); test
  tools such as pyatv and host mixers change it, and it is persisted.
- Useful checks: `tools/send.sh --tone 440 <host>` (TCP), `/tone?freq=440&ms=500`,
  pyatv `atvremote --protocol raop stream_file=...` (AirPlay; it sends wrong lengths for
  non-ASCII track info), any DLNA control point or
  Home Assistant (DLNA), `aplay -D hw:CARD=Aria` on a Linux host (USB).
- `/status` counters to watch: `underruns`, `drift_drops`, `drift_repeats`,
  `buffered_ms` vs `target_ms`, `airplay.lost`, `dlna.state`.
- USB audio through a VM's USB passthrough (QEMU) can inject stale samples into
  silent packets; judge silence and glitch behaviour from a real host. With `isobsize=1,isobufs=48` on QEMU's
  `usb-host` device every sample arrives as it was sent (it misplaces packets of different sizes in one transfer).

- `idf.py menuconfig` options `FREERTOS_USE_TRACE_FACILITY` and
  `FREERTOS_GENERATE_RUN_TIME_STATS` add `GET /api/tasks`: CPU share since the last call
  and unused stack of every task.
- Internal RAM is what runs out first (`free_internal` in `/status`): with Bluetooth on and everything playing 45 KB are left since 2026-12-31, before that 2 to 6, and AirPlay, the optical output and updates failed for it,
  mostly without a word. So check every `xTaskCreate`, and put into PSRAM what can be there:
  - fixed variables: whole files in `main/psram.lf`, single ones with `EXT_RAM_BSS_ATTR`; those of the network libraries go there by `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`. Not what interrupts or the audio task use.
  - stacks of tasks that never write flash (`xTaskCreatePinnedToCoreWithCaps`). They end with `psram_task_end()`, and `control_run()` writes the flash for them.
  - `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` stays at 16 KB: with 1 KB, 40 KB more were free, but decoders and encoder took 3 % of a core more each.

## Hardware plans

`docs/wiring.md` has the planned full build: PCM1808 ADC (line in), a classic ESP32 as
Bluetooth radio, a TTP224 touch module on the S3, a 128×32 I2C OLED
(SSD1306), a BH1750 light sensor (0x23) and a NeoPixel on GPIO 17. All of it but the NeoPixel has firmware (above). Pins to avoid on the S3-PRO: 9–14 (microSD, left empty in the full build), 19/20 (USB),
35–37 (PSRAM), 40–42 (LEDs), strapping pins 0/3/45/46.

The plan is to test that on a breadboard and then build `hardware/s3/`, one board with bare chips
(six touch springs in a cross on the S3's own touch inputs, wire holes for an optional knob, a 128×32 SSD1306 module and a
VEML7700 light sensor on the I2C bus; the ESP32 also runs eight of the nine LEDs, plug detection, supply measurement and a PDM
microphone: pin table in its README).
JLCPCB's Economic service places most parts; `design.py` says which not (`FACTORY_SKIP`). `./build.sh keep` reuses the
last routing in `out/` as long as no part moves.
It is generated by scripts:
change `design.py`, run `build.sh` (KiCad 9, Freerouting), never edit the KiCad files by hand. Any
move changes the whole routing; `s3/check.py` guards the noise rules, so fix the cause rather than its limits. Goal of it all: receive Bluetooth or line-in on one
Aria and play it in time on the others, over the home Wi-Fi.
