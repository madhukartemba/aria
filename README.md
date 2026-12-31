# Aria

A Wi-Fi speaker built from an ESP32-S3 (Edgehax S3-PRO, N16R8) and a PCM5102 I2S DAC.

Ways to play to it (the newest source takes over the speaker):

| Source | From | Formats |
|---|---|---|
| **AirPlay** (AirPlay 1 / RAOP, port 5000) | iPhone, iPad, Mac, iTunes, any AirPlay app | ALAC, 44.1 kHz |
| **DLNA / UPnP renderer** (port 49152) | Android apps (BubbleUPnP, Hi-Fi Cast, ...), Home Assistant, Music Assistant, Windows "Cast to device" | MP3, AAC / HE-AAC, M4A, FLAC (up to 96 kHz / 24-bit), WAV, OGG Vorbis, L16; HTTP and HTTPS, internet radio |
| **Raw PCM over TCP** (port 7777) | `tools/send.sh` | s16le, 44.1 kHz, stereo |
| **USB audio** (the port marked "PROG") | Mac, Windows, Linux, iPad, Android: no driver needed | 44.1 or 48 kHz, 24-bit, stereo |
| **Line-in** (needs a PCM1808 module, [wiring](docs/wiring.md#pcm1808-adc)) | Turntable with preamp, TV, anything with a line or headphone output, up to about 1 V RMS. Turn it on in Settings; it then plays by itself when there is sound. **Always mix line-in** adds it to other music instead of taking turns (up to 48 kHz). In a group it is heard 280 ms later, or with **Low delay** about 60 ms ([how](docs/link.md#low-delay-for-a-groups-line-in-and-usb)) | 24-bit, 44.1 or 48 kHz |
| **Bluetooth** (on the ESP32-S31 board, or with an ESP32 devkit as the radio on `hardware/s3-modules/`; the latter works with a phone since 2026-12-30) | Any phone or computer. Tap **Connect a phone** in Settings: Aria can be found for three minutes. Only phones let in this way can connect | AAC or SBC, 44.1 or 48 kHz |
| **Synchronized playback** (UDP port 7778, experimental) | Another Aria that leads a group, or `tools/sync.py` on a computer: several Arias playing in time | s16 or s24, 8 to 96 kHz |

- `firmware/`: ESP-IDF v6.1 firmware. I2S out on GPIO 4/5/6 in 32-bit, with the DAC clock following each stream's sample rate. Web app on port 80 (`http://aria.local/`).
- `tools/send.sh`: streams any file, URL or test tone with ffmpeg and nc.
- `tools/sync.py`: plays a file or URL on several Arias at once, in time (`docs/sync.md`, which also says how
  to make one Aria play on up to four others).
- `app/`: Android app (Flutter).
- `docs/setup.md`: what to install on a new computer (firmware, tools, circuit board).
- `docs/wiring.md`: wiring and DAC jumper settings.
- `hardware/s3/`: the Aria board with the ESP32-S3, with bare chips and everything on it (design, not built yet).
- `hardware/s3-modules/`: a board that takes ready-made modules (S3-PRO, ESP32 devkit, DAC, ADC, display, touch, light sensor), for soldering by hand, and its 3D-printed case (routed, not built yet).
  It has a build of its own, see below. [Testing it](hardware/s3-modules/README.md#testing-it).
- `hardware/s31/`: the smaller board with one ESP32-S31, and its 3D-printed case (first boards ordered on 2026-12-25, not built yet).
  The firmware builds for it but has never run on one. [First power-up](hardware/s31/FIRST_POWER.md).

## Build and flash

```bash
. ~/esp/esp-idf/export.sh
cd firmware
# Optional: build your Wi-Fi in. Without it, set up Wi-Fi from a phone (below).
printf 'CONFIG_ARIA_WIFI_SSID="..."\nCONFIG_ARIA_WIFI_PASSWORD="..."\n' > sdkconfig.secrets   # git-ignored
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor          # over USB, the port marked "UART"
curl --data-binary @build/aria.bin http://aria.local/ota   # or over Wi-Fi (several speakers: use its own address)
```

The port marked "PROG" is the USB speaker, so it is no longer a serial port: flash and
read logs through the "UART" port (a USB-serial chip, `/dev/ttyUSB0` or `/dev/ttyACM*`),
or update over Wi-Fi. To get the PROG port back as "USB JTAG/serial" (for `idf.py flash`
or JTAG debugging), turn USB audio off and restart:
`curl -X POST "http://aria.local/api/usb?on=0"` (`on=1` turns it back on). A board that
won't boot can always be flashed through the UART port: hold BOOT, tap RST.

**For the board with modules** (`hardware/s3-modules/`), which adds Bluetooth and the TTP224 touch board: the first time over USB, since it divides the flash differently.

```bash
idf.py -B build-modules -D ARIA_BOARD=modules build
idf.py -B build-modules -D ARIA_BOARD=modules -p /dev/ttyUSB0 flash monitor
curl --data-binary @build-modules/aria.bin http://aria.local/ota     # later, over Wi-Fi
```

After changing `sdkconfig.secrets` or `sdkconfig.defaults`, delete `sdkconfig` so the new values are picked up.
Names, ports and features are in `idf.py menuconfig` under "Aria".

## First-time setup

With no Wi-Fi set up (or if it can't reach its network for five minutes), Aria opens an open
Wi-Fi network called **Aria-Setup-XXXX**. Join it with a phone: the setup page opens on
its own (or go to `http://192.168.4.1/`). Name the speaker, pick your Wi-Fi, enter the
password. Aria saves the network once it has joined, and the setup network closes a
minute later. Then open `http://aria.local/` on your own Wi-Fi: it is the website of all your speakers.
Each speaker also has an address after its name, for the API: "Living Room" is `living-room.local`, one that is
just called "Aria" is `aria-xxxx.local`.

A network Aria can't join is never saved: it goes back to the one that worked.
Settings → Reset to factory settings forgets the network, name and volume.

The Android app does the same: **+ → Set up a new speaker**.

## Phone app

An Android app (7.0 or newer) that finds every Aria on the Wi-Fi by itself:

- all speakers in one list, with volume and play/pause for each; those that play together share a card, and there can be several such groups
- now playing, previous/next, seek (DLNA) and mute
- equalizer with presets and a curve you can drag
- saved groups at the top of the list ("Bedroom", "Upstairs", and "Everywhere" by itself): a tap makes these speakers
  play together, another one ends it, holding one changes it. If one of them plays something already, that goes on.
  The speakers keep them, so every phone and the page for all speakers have the same ones
- playing together: hold a speaker and put it on another one. Out of a group again: hold its name and put it on the place at the lower edge.
  Both can be undone. Or "Play on other speakers too" on a card, then tick them (up to five in a group). One slider and a mute button for all,
  and the same for each. Music that one of them plays goes on, on all of them. To take a speaker from another group, just tick it; the others there stay together
- a stereo pair: one speaker plays the left side, another the right, when they play together (alone, each plays both); or mono
- a volume limit for each speaker
- this phone in the group too: it plays along in time, at its own volume, also with the screen off (Android 8 or newer)
- weak Wi-Fi in a group: a speaker or phone that it does not reach well gets compressed sound for as long as that lasts, all others the original.
  The card says so ("compressed for Kitchen")
- on a group's card also what is set for the whole group: low delay, sleep timer, stereo pair (two speakers) and Separate
- sleep timer: the music fades out, on all speakers of a group, and pauses
- output delay: for a speaker that is late in a group because of what is connected to it (an Echo's line-in, a TV)
- line-in and optical output: on or off, and whether line-in is mixed into other music
- low delay for line-in and USB in a group: about 60 and 85 ms instead of 280, for films, games and instruments. Its button on
  the group's card is filled while it works; "ready" waits for such sound, "waiting" for speakers that do not reach each other
- what plays in numbers: format, sample rate, bits, bitrate and, for line-in, USB and a phone's sound, the measured delay until it is heard
- playing this phone's sound: what YouTube Music and other apps play is heard on Aria, half a second later, or with "Low delay" about 0.15 s later (for videos; a Wi-Fi that hangs is heard then)
  (Android 10 or newer; some apps do not allow it). Its notification has the speaker's volume, or in a group that of all speakers, and Stop, so the app can stay closed
- rename a speaker: tap its name, or hold it in the list (in a group: the sliders sign beside it)
- play a sound to hear which speaker is which
- play on Bluetooth headphones or another Bluetooth speaker instead, or as well: one tap, they are remembered, and the volume sets theirs if they allow it; music above 48 kHz then plays at half its rate, 48 or 44.1 kHz (speakers that have Bluetooth)
- Bluetooth on or off, and connecting a phone
- touch pads on or off (speakers with a TTP224 touch board): tap = play or pause, swipe = previous or next, hold on the right or left half = louder or quieter
- volume that adjusts to the noise in the room, and a sound check (speakers with a microphone, which only measures: nothing is recorded or sent)
- startup sound, display brightness (by hand, or with the light in the room: it remembers how bright you like it in which light), turning its picture round, another Wi-Fi, signal strength, restart
- setup of new speakers
- updates itself
- black and white like Aria's display: light, dark, or the same as the phone

**Install it:** open <https://aria.madhukartemba.in/app> on the phone and allow your browser to install apps
when Android asks. After that the app tells you about new versions and installs them itself
(it asks the website when you open it and every 15 minutes while it is open; ⋮ → Check for updates does it at once).

Factory reset and installing firmware from a file are in the web app. To build it yourself, take
[Flutter](https://flutter.dev) 3.50 and a phone with USB debugging:

```bash
cd app
flutter build apk --release
flutter install
```

## Use

- **AirPlay**: pick "Aria" in the AirPlay menu.
- **DLNA**: pick "Aria" as the renderer / output in a DLNA app. Home Assistant finds it on its own (DLNA Digital Media Renderer integration). It keeps the name the speaker had when it was added: after renaming an Aria, rename it in Home Assistant too.
- **TCP**:
  ```bash
  tools/send.sh song.mp3 <speaker-ip>
  tools/send.sh --tone 440 <speaker-ip>
  ```
- **USB**: plug a computer, phone or tablet into the port marked "PROG" and choose
  "Aria" as the sound output. The computer's volume keys set Aria's volume while it plays.
  It takes over the speaker when sound starts (if something else is playing, only after
  3 s of continuous sound, so notifications don't interrupt music) and lets go after 5 s
  of silence. It runs at 24-bit, at 44.1 or 48 kHz as the computer
  picks (on a Mac: Audio MIDI Setup), and paces the computer to its own clock, so
  nothing is dropped or repeated to keep in step.
- **Play to any speaker of a group** (AirPlay, DLNA, USB, line-in): the whole group plays it. To play something on one speaker only, take
  it out of the group first.
- **Volume in a group**: AirPlay, DLNA, a computer on USB and the touch points turn all speakers that play together up or
  down. The differences between them stay.
- **Switching sources**: the newest source plays. When it ends and the one it interrupted
  (AirPlay or USB) is still sending, Aria goes back to that one after a second.
- **Controls**: play/pause, previous and next in the web app act on whatever is playing.
  DLNA tracks also have a seek bar (next needs a queued track). For AirPlay, Aria asks the
  sending device, which may ignore it. For USB it presses the computer's media keys.
- **Equalizer**: ten bands in the web app (peak, shelf, high-pass, low-pass, notch) with a
  curve you can drag, presets and undo. It accepts parametric EQ text from
  [AutoEq](https://autoeq.app), REW and Equalizer APO: paste it in the app, or
  `curl --data-binary @ParametricEQ.txt http://aria.local/api/eq`. "Automatic level"
  lowers the volume just enough that boosts don't distort. When off, audio passes through
  untouched.
- **Website**: `http://aria.local/` in any browser at home, on a computer or a phone, for all speakers at once: what plays where, volume and mute, who
  plays together (drag a speaker onto another), low delay, sleep timer and stereo pair of a group, and saved groups ("Bedroom", "Everywhere"), which are the same in the phone app. The sliders sign opens one speaker's
  equalizer and settings. It does not matter which speakers are on: one of them hosts the website, one that is idle and has a good reception if
  possible, and if it is switched off another takes over within a quarter of a minute (at once if it only restarts). A speaker's own address
  (`http://living-room.local/`) leads there; its IP address shows the same website, for devices that cannot find names with `.local`.
  No internet or account needed.
- **Updates**: speakers look for signed releases on GitHub and install them one after the other, at a time when it is usually quiet, without the
  startup sound; if one does not work they go back to the version before. "Update now" in the app or on the website does it at once, and it can be
  turned off ([docs/firmware-release.md](docs/firmware-release.md)).
- **One speaker's page**: now playing (with track
  details, if the sender shares them; a Mac sending all its sound over AirPlay does not), volume and mute; Settings has rename, the startup sound, Wi-Fi, firmware updates,
  restart and factory reset. On a phone, "Add to Home
  Screen" makes it an app icon.
- **API**: `GET /status`, `/volume?level=40`, `/mute?on=1`, `/tone?freq=440&ms=500`,
  `GET /api/wifi/scan`, `POST /api/wifi` (`ssid=...&password=...`), `POST /name` (the
  name as the body), `POST /api/usb?on=0` (USB audio, applies after restart),
  `POST /api/chime?on=0` (startup sound), `POST /api/display?brightness=60` (1 to 100) or `?auto=1` (follow the light sensor) or `?forget=1` (what it learned) or `?turned=1` (mounted upside down), `GET /api/bluetooth` (headphones),
  `POST /api/bluetooth?on=1`, `?pair=1`, `?search=1`, `?connect=ID` (or `none`), `?here=1` or `?forget=1` `POST /api/mic?follow=1` or `?check=1` (ESP32-S31), `POST /api/touch?on=0` or `?turned=1` (touch pads, left and right swapped), `GET|POST /api/eq` (equalizer),
  `POST /api/control?cmd=playpause` (or `next`, `prev`, `seek&ms=90000`),
  `POST /api/delay?ms=200` (what is connected to the output is that late, up to 500: a group makes up for it),
  `POST /api/group?low=1` (low delay for line-in and USB in this speaker's group), `POST /api/group?volume=40` and `?mute=1` (of the whole group),
  `POST /api/limit?volume=70` (it never gets louder, 10 to 100), `POST /api/channel?play=left` (or `right`, `mono`, `stereo`),
  `POST /api/sleep?minutes=30` (sleep timer, up to 600; 0 turns it off),
  `GET /api/speakers` (all on this network), `GET|POST /api/groups` (the saved groups, see `firmware/main/saved_groups.h`),
  `GET /api/update`, `POST /api/update?cmd=check|install` and `?auto=0|1` (new firmware), `POST /ota` (firmware from a file), `POST /api/reboot`, `POST /api/reset`.
  With several speakers use the address of the one you mean: `aria.local` is any of them.
- **Display** (optional, 0.91" OLED, `docs/wiring.md`): title and artist, level bars and progress while playing, the volume when it
  changes, name and IP address when idle. It turns off after a minute without sound. Its brightness is in the web app's Settings, and so is "Turn the display round" for one that is mounted upside down. With a VEML7700 or BH1750 light sensor
  on the same two wires it gets darker with the room, and learns from you: set it brighter or darker, and it remembers that for this light.
- **Rename**: on the web app, or `curl --data-binary 'Living Room' http://aria.local/name`.
  AirPlay and DLNA pick it up right away (no reboot) and it is kept across reboots. Its address
  changes with it: `http://living-room.local/`.

## DLNA notes

- Play, pause, stop, seek, volume, mute and queued next track (gapless when the sample rate is the same) are supported. Seek works for MP3, AAC, FLAC and WAV files (not M4A, OGG or live radio); it uses HTTP Range requests, or reads ahead if the server has none.
- MP4/M4A files must have the index at the front (`ffmpeg -movflags +faststart`), as most do; the speaker streams and cannot jump to the end of the file.
- 24-bit files play at full 24-bit resolution (the audio path is 32-bit, including volume).

## Licenses

The ALAC decoder in `firmware/components/alac` is Apple's (Apache 2.0). The USB audio driver in `firmware/components/usb_device_uac` is Espressif's `usb_device_uac` 1.3.2 (Apache 2.0), with changes listed in its README. The display's fonts are made from [Outfit](https://github.com/Outfitio/Outfit-Fonts) and [Inter](https://github.com/rsms/inter) (SIL Open Font License 1.1). DLNA decoding uses Espressif's `esp_audio_codec` (fetched by the component manager, Espressif license: for use on Espressif chips).
