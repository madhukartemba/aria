# airplay2 (vendored for Aria)

AirPlay 2 and AirPlay 1 receiver, from
[rbouteiller/airplay-esp32](https://github.com/rbouteiller/airplay-esp32) at `35be6fc`,
Copyright (C) 2026 Remi Bouteiller and the airplay-esp32 contributors, GPL-3.0-or-later with
an additional permission for Espressif's binary components (`LICENSE`, `LICENSE-EXCEPTION`).

Taken: `rtsp/`, `hap/` (pairing), `plist/`, the clocks and advertising (`clock/`) and the
receive, decode and schedule part of `audio/`. Left out: outputs, DSP, displays, Bluetooth,
Sendspin, settings and web UI. Aria supplies those through `include/airplay2.h`, which
`port.c` maps onto the few functions the receiver expects.

Changes (most are marked `Aria:`):

- A connection takes the receiver over only when it starts a session, and after the
  previous session has been cleaned up completely.
- `event_channel.c`: media commands and volume changes to AirPlay 2 senders. The messages
  follow [Shairport Sync](https://github.com/mikebrady/shairport-sync), Copyright (c) Mike
  Brady 2017--2026, MIT License.
- Unknown codecs are refused instead of being decoded as ALAC; uncompressed audio works.
- ALAC is decoded by `components/alac`.
- Property list strings may contain any character.
- The clock task runs only while a sender is connected; the resend scan is skipped when
  nothing is missing.
