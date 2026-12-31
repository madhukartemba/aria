# Playing in time on several Arias

One device, the **leader**, sends audio with the time at which each packet is to be
heard. The **followers** know the leader's clock and play every packet at its time. All of
it goes through the home router.

Every Aria can lead and follow. `POST /api/group` on one of them, with the IP addresses of up
to four others as the body, makes these play whatever the first one plays: AirPlay, DLNA, USB
or TCP. An empty body ends the group. `GET /api/group` shows who is there. The phone app
and the website do this with **Play on other speakers too** on a speaker's card.

```bash
curl --data-binary '192.168.0.51 192.168.0.52' http://192.168.0.50/api/group
curl http://192.168.0.50/api/group
curl -X POST http://192.168.0.50/api/group                # each on its own again
```

- Each speaker has its own volume, mute and equalizer. What sets the volume of the music (AirPlay, DLNA, USB, the touch points)
  sets that of all, if it goes to the leader: the loudest gets that volume, the others keep their distance (`group_set_volume()`).
  By hand: `POST /api/group?volume=40`, `?mute=1`. A speaker that plays something of its own meanwhile is left alone.
- `POST /api/channel?play=left` on one and `play=right` on another make a stereo pair. That only counts while they play
  together: alone, each plays both sides.
- With only one Aria, a Mac can be the second speaker: `firmware/test/mac_speaker.py`, then tick
  **Mac** in the phone app. It is meant for trying things out. With several addresses on the Mac
  (`sudo ifconfig en0 alias 192.168.0.61 255.255.255.255`) it is as many speakers:
  `mac_speaker.py 192.168.0.60 192.168.0.61`.
- The Android app can make the phone a member as well (**This phone**): it runs the same `sync.c`. A Bluetooth
  headphone on it is later than the 200 ms sent ahead allow; it then plays that much after the others.
- What is connected to a speaker may add a delay of its own: an Echo's or a TV's line-in, a Bluetooth sender.
  `POST /api/delay?ms=200` on that speaker (**Output delay** in the settings of both apps, up to 500 ms) makes
  it play that much before the others. Set it by ear. The leader then starts later by as much as it has to.
- USB is heard about 0.25 s later than without a group, too late for the picture of a film.
  The other sources have that much buffered anyway.
- The group is kept over a restart. A member that has got another IP address is found again
  by its ID (mDNS, `id` in the TXT record of `_aria._tcp`).
- `state` of a member is `playing`, `ready` (nothing plays, or it plays something of its own)
  or `away`.
- `low`: whether line-in and USB may go straight to the members with a low delay (`POST /api/group?low=1`), `direct`: whether they all
  hear the leader directly. How that works: [link.md](link.md#low-delay-for-a-groups-line-in-and-usb).
- Every member gets its own copy over Wi-Fi: 1.5 Mbit/s each for CD quality, 4.9 for
  96 kHz/24-bit, and each packet goes through the air twice, to the router and from it.

A computer can lead too:

```bash
tools/sync.py song.flac 192.168.0.50 192.168.0.51     # the speakers' addresses
tools/sync.py --tone 440 --drop 5 aria.local          # test: lose 5 % of the packets
```

It prints a line per second and speaker: how far off the speaker is, how much its DAC clock
is trimmed, and packets recovered and lost.

## How a follower keeps time

1. **The leader's clock** (`sync_core.c`). The follower sends its time, the leader answers
   with its own, as in NTP. Half of any extra waiting on the way ends up as error, so a
   Kalman filter for the difference and its drift trusts slow round trips less. Playback
   starts after 20 exchanges (0.4 s).
2. **When a sample is heard** (`audio.c`). The playback task fills the DMA buffers itself.
   A buffer that has just finished plays again after the other five, so the time its first
   sample is heard is known when it is filled.
3. **Following.** At the start the position is set to the exact sample. From then on the
   DAC clock is trimmed by some ppm (the fraction of its divider, one register write), so
   no samples are dropped, repeated or resampled. An error above 3 ms is a jump, and the
   position is set anew with a short fade.
4. **Lost packets** are asked for again every 25 ms until they are due. One that never
   comes is replaced with silence, faded at both ends.

If another source starts on a follower, that one plays; the follower rejoins after it.

If the leader's next song starts while a follower plays something of its own, that is not
interrupted either; the follower joins once it is free.

## How a leader does it (`group.c`)

1. **Reading ahead.** The leader plays its buffer as always, but starts 200 ms later. Meanwhile
   `group.c` reads the same frames ahead of the output (`audio_tap_*`) and sends them, before
   equalizer and volume, with the time at which they will be heard here.
2. **That time** follows from when the output has played every buffer so far, smoothed over
   some 0.2 s (`sync_line_t`). At the start the first frame is played at the announced time, to the frame.
3. **A source with its own clock** (AirPlay, USB) no longer has single frames dropped or
   repeated. The leader trims its DAC clock instead and tells the followers by how much in
   TIME_RESP, so they change speed at the same moment.
4. **A break** (pause, seek, another source) starts a new session, which stops the old one at once.
   Between songs a session without audio stays open, so the followers already know the clock.
5. **After the end of a group** the leader goes on reading its socket. Followers that missed the
   goodbye ask for 3 s more, and packets that nobody reads keep the Wi-Fi driver's receive
   buffers: once 64 waited, the leader was off the network until it was restarted.

6. **Output delays** (`output_delay.c`). A follower whose sound is heard later than it leaves the DAC plays
   everything that much before `play_at` and says so in its REPORT. The leader sends 200 ms ahead plus the largest
   of these delays, in steps of 100 ms. A longer lead is set at once, which breaks off the music for as long
   if the source has too little buffered (USB, line-in); a shorter one waits for the next pause. The
   leader's own delay is added to every `play_at` instead, as the others have to wait for it.

7. **Never much on its way** (`has_room()`, `tell_audio()`). Each speaker says every 40 ms what it has got (GOT), and the leader
   keeps at most 120 ms of audio on its way to it, plus one packet for every GOT. Without that, a speaker that lost its power
   took the whole home off the Wi-Fi: the leader went on sending for 3 s, some 600 packets, and the access point (a TP-Link
   Archer AX23) tried each of them about ten times at its slowest rate, ahead of all other traffic. It got through some six
   a second, so nothing else worked for up to three minutes. With it, power cuts cost 3 to 7 s each. A speaker with older firmware
   does not send GOT; it gets nothing more after 0.5 s of silence.
   What has to wait is sent later, in order, for each speaker on its own: this Wi-Fi often stands still for a tenth of a second.
   Leaving those packets out, for the speaker to ask for them, made it worse: up to 65 of 2,600 packets were lost for good in 13 s, now none.
   A restart from the app or after an update was never a problem, since the speaker says goodbye.
8. **Audio has the normal Wi-Fi priority**, only the clock's packets the high one. Until 2026-12-28 all had the high one (DSCP 46). Then
   whatever an access point could not deliver came before everything else in the home, also without a speaker that
   was gone: once a way through a repeater was so slow that everything arrived too late, for minutes, and the Wi-Fi came back
   within two seconds of ending the group. Measured by cutting off a playing speaker for 14 s: with the high priority the other
   devices lost 14 to 100 % of their pings in three tries, with the normal one none in five.
9. **A rest for a way that is jammed** (`watch_way()`). If everything a speaker gets is too late for a second, it gets nothing for a
   second, then for two, up to 16. A follower therefore has to take the next packet however far ahead of the last one it is: until
   2026-12-29 it ignored those more than 2048 packets ahead (16.3 s at 44.1 kHz, 5 s at 96 kHz), and stayed silent for good after a
   long rest (`longjam` in `group_test.py`). When comparing losses, keep in mind that one short jam costs a whole rest: hundreds of packets.

10. **Volume** (VOLUME). Sent again every 0.1 s until a REPORT has its number, for 3 s. Followers tell their volume, limit and mute in
   every REPORT, at once after a change. A phone has none to set (255). The sleep timer's fade is in the audio itself (`fade()`).
11. **Whoever is played to leads** (`shall_lead()`, LEAD, LED), so that nobody has to know which speaker that is: when a REPORT says that a
   follower plays something of its own (`busy`), the leader gives the group away. Not for what a speaker was playing when it came into the group,
   which our audio cuts off. A source that had been cut off and only goes on by itself (`resumed` in `audio_stats_t`) gets it after 8 s without
   music from the leader, or it would take over between two songs. The volume that the source sets then, before, during or after the change, is the group's: everybody gets their share once they can take it, the old leader when it has stopped its own music (`settle()`).
12. **Coded sound for who is hard to reach** (CODED, `struggles()`, `calm()`, `code_task()`; `stretch.c` around the codec of [link.md](link.md)).
   Everybody gets the original, until sound is missing at a speaker or phone, or a packet has twice in 10 s taken more than 0.1 s. That one
   then gets 0.5 Mbit/s instead of 1.4 (44.1 kHz/16-bit) to 4.6 (96 kHz/24-bit), in a half to a sixth of the packets. Above 48 kHz all go together,
   since mostly it is the leader's own Wi-Fi that has too much to carry.
   - A packet has 15 ms and can be decoded without any other. The follower turns it into the same packets that it would have got (`on_coded()`), so asking
     again, timing and playing are as always, and it can change with every packet.
   - After a minute without trouble the original is tried: it is sent as well, first every fourth part of it, then more, for 8 s, to one speaker at a
     time. So trying cannot be heard. If packets are slow three times, or sound is missing, the next try is after 2 minutes, then 4, up to 16.
   - Above 48 kHz every second sample is sent and the rest worked out again, so nothing above 20 kHz is left.
   - It is not for a Wi-Fi that stands still: nothing gets through then, coded or not, and after 0.2 s there is a gap.
   - `members[].coded` in `/api/group`; the group's card says "compressed for Kitchen". `CONFIG_ARIA_CODED_ALWAYS` is for measuring.

## Measured with an Aria as leader

One Aria over home Wi-Fi, with a computer as the follower (`group_sim` with 0 as its port), which
checked every sample. "Error" is the follower's own average, read every 4 s; two real speakers
side by side have not been measured yet.

| Test | Error | Packets lost for good |
| --- | --- | --- |
| 30 s of TCP, 44.1 kHz/16-bit | at most 66 us | 0 (32 recovered) |
| 28 s of DLNA, 96 kHz/24-bit, with a pause and a seek | at most 165 us | 0 (71 recovered) |

`firmware/test/group_test.py` runs the real `audio.c`, `sync.c` and `group.c` as up to five
speakers on a PC, with clocks up to 60 ppm apart, 1 to 2 % of the packets lost and a source that is 70 ppm
fast, and compares when their simulated DACs play each sample: within 0.2 ms, mostly within 0.1 ms.

How many followers (`ARIA_GROUP_MAX`, 4 unless changed): simulated ones on one Mac with fast
5 GHz Wi-Fi, the leader on 2.4 GHz with 20 MHz, CD quality over TCP, 8 to 14 s each. With 8
nothing was lost, with 9 and 10 up to 2 %, and from 11 on none of them played and the leader's own
music broke off. Followers on 2.4 GHz share the air with the leader, so expect fewer.

Three speakers at home (2.4 GHz, 2026-12-30), DLNA:

| Music | Original | Coded |
| --- | --- | --- |
| 44.1 kHz/16-bit | nothing lost in 170 s | nothing lost in 40 s |
| 96 kHz/24-bit | the leader's own buffer ran empty; about a second of sound lost in the first 7 s | nothing lost in 175 s; it took over after 0.6 s |

Load of the S3 with coded sound, of one core each:

| | Leader: coding (core 1) | Leader: core 0 in all | Follower: receiving and decoding (core 0) |
| --- | --- | --- | --- |
| 44.1 kHz FLAC or MP3 | 23 % | 50 % | 20 % |
| 96 kHz/24-bit FLAC | 43 % | 99 % | 35 % |

The equalizer is on core 1 as well: ten bands at 96 kHz (more than a third of it) and coding are more than it can do, and the others then lose a lot. The
original does not get through to two speakers at 96 kHz either.

## Measured with a computer as leader (one speaker)

With `CONFIG_ARIA_SYNC_PROBE` the S3 times when test clicks appear on its I2S data pin, and
`tools/sync.py --probe` compares that with the schedule.

| Test | From the schedule | Spread | Packets lost for good |
| --- | --- | --- | --- |
| 15 minutes, 44.1 kHz, 1 % of the packets dropped | -10 us | 3 us | 0 (1155 recovered) |
| 40 s, 44.1 kHz | -4 us | 11 us | 0 |
| 40 s, 48 kHz, 5 % dropped | -17 us | 41 us | 0 (about 290 recovered) |
| 40 s, 96 kHz/24-bit | -28 us | 47 us | 0 |
| 30 s, four parallel downloads from the speaker | -20 us | 55 us | 0 |

The first seconds are the least exact: most of 18 starts were within 0.05 ms, the worst
0.3 ms, and it settles within some seconds.

The time is taken on the follower's idea of the leader's clock. A network that is
permanently slower in one direction than in the other shifts that by half the difference,
which this test cannot see. It takes two speakers side by side to measure it.

`firmware/test/sync_test.c` simulates two followers with imperfect clocks: at most 0.03 ms
apart on a quiet network, below 1 ms on a very bad one.

## Protocol

UDP, port 7778 on the follower; the leader uses any port. Little-endian, packed. Anyone on
the network can play, as with the other sources.

Every packet starts with `"AS"`, version `1` (u8), type (u8), session (u32, random, new for
each stream).

| Type | Direction | Fields after the header |
| --- | --- | --- |
| 1 HELLO | to follower | As AUDIO, without samples: lets followers learn the clock before the audio, and whether the group has a low delay (`FLAG_LISTEN`) |
| 2 AUDIO | to follower | seq u32 (from 0), rate u32, frames u16, format u8 (1 = s16, 2 = s24), flags u8 (bit 0: sent again), play_at i64, samples (stereo) |
| 3 END | to follower | seq u32: one past the last packet; 0 = stop now |
| 4 TIME_REQ | to leader | t1 i64 |
| 5 TIME_RESP | to follower | t1, t2 (request received), t3 (answer sent), i64 each; speed f32: how many ppm faster than `rate` the leader plays right now (may be left out: 0) |
| 6 RESEND | to leader | seq u32, mask u64: bit n asks for seq + n |
| 7 REPORT | to leader | state and statistics once a second, the speaker's ID and its output delay, see `report_t` in `sync_proto.h` |
| 8 PROBE | to leader | at i64: when a click left the chip (development builds) |
| 9 DIRECT, 10 BEACON | to everybody, without the router | see `sync_proto.h` and [link.md](link.md#low-delay-for-a-groups-line-in-and-usb) |
| 11 GOT | to leader | next u32: one past the newest AUDIO that has arrived, 0 = none yet. Every 40 ms and after 10 packets, every 200 ms while nothing arrives |
| 12 VOLUME | to follower | number u32 (never 0, a newer one is higher in its session), volume u8 (0 to 100), muted u8. The answer is a REPORT |
| 13 LEAD | to follower | "the group is yours": count u8, then for each of 8 places address u32 (0 = the leader itself) and ID. At the end the seconds left of the sleep timer u32 (0 = off). Every 50 ms until there is a LED. The leader has ended its group before |
| 14 LED | to leader | it leads now. Its HELLO makes the old one a follower. Without a LED in 2 s the old one has its group back |
| 15 CODED | to follower | instead of the 2 to 6 AUDIO packets with the same sound, if its REPORT says that it understands them (`coded`): seq u32 of the first (a multiple of their number), play_at i64, flags u8 (bit 0: sent again), then 4 pieces, or 5 above 48 kHz: each its length u8 and its bytes (`stretch.h`) |

- Times are microseconds on the leader's clock, which may start anywhere but must not jump.
- `frames` is the same for the whole session (at least 64) and the samples are at most
  1440 bytes: 360 frames for s16, 240 for s24. Rates from 8 to 96 kHz.
- Send 200 ms ahead, plus the largest `delay_ms` in the reports. A follower holds 512 packets, 1.3 s at 96 kHz/24-bit.
- Never have more than about 120 ms of audio on its way to a follower that has not said GOT and send audio at the normal priority (why: [above](#how-a-leader-does-it-groupc)).
- A new session replaces the old one. A follower gives up 3 s after the last packet.
