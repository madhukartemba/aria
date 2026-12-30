# Direct packets between speakers: test of 2026-12-27

Can a group play with much less than the 200 ms that packets through the router need? Measured with
`tools/link_test.py` and firmware with `ARIA_LINK_TEST` (`firmware/main/link_test.c`): one Aria sends 250 bytes
every 5 ms, another one notes when each packet arrives. Two S3-PRO in one home (-45 to -54 dBm), channel 3, mostly
while the two also played as a group through the router.

| Way | Lost | 99 % within | 99.9 % within | Worst |
| --- | --- | --- | --- | --- |
| UDP through the router | 0 | 18 to 28 ms | 82 to 117 ms | 136 ms |
| Direct to one speaker, 24 Mbit/s, confirmed | 0 to 0.4 % | 5 to 12 ms | 10 to 53 ms | 82 ms |
| Direct to all, 18 Mbit/s, not confirmed | 2 to 7 % | 4 ms | 7 to 34 ms | 57 ms |

"Within" is counted from the fastest packets. Pieces of 5 ms missing per minute, if every packet to all speakers also
carries the sound of earlier ones (four runs of a minute):

| Copies, at packets | within 15 ms | 20 ms | 25 ms | 30 ms | 40 ms |
| --- | --- | --- | --- | --- | --- |
| 1 | 208 to 811 | 206 to 811 | 205 to 811 | 203 to 811 | 203 to 811 |
| 3 (0, 1, 2) | 6 to 19 | 3 to 12 | 2 to 11 | 0 to 11 | 0 to 11 |
| 4 (0, 1, 2, 3) | 6 to 19 | 3 to 11 | 2 to 7 | 0 to 4 | 0 to 2 |
| UDP through the router, 1 | 370 | 197 | 133 | 115 | 96 |

**`esp_now_send()` is not usable here** (ESP-IDF v6.1, connected to an access point): in about every second run of
20 to 60 s the driver stopped confirming packets. All 16 send buffers stayed taken, and nothing was sent any more, also
not to the router, until a restart; receiving went on. It happened at every rate, to one and to all, also without a rate set,
and without `AMPDU_TX`. The same frames built by hand and sent with `esp_wifi_80211_tx()` (`send_raw()`): not once in
11 runs, 100,000 packets. The receiver can stay with `esp_now_register_recv_cb()`.

## Larger packets

With copies a packet has to be about 950 bytes (4 x 230). `send_raw()` splits them into elements of 250 bytes. While the
group also played through the router, 19 % of them were lost, with gaps of up to 190 ms; without that traffic, which a
direct link replaces, 4 to 5 % at 18, 36 and 54 Mbit/s, 99.9 % of the others within 8 to 28 ms. Missing pieces of 5 ms
per minute, 950 bytes every 5 ms at 54 Mbit/s, two runs of 160 s without the group:

| Copies | within 15 ms | 20 ms | 25 ms | 30 ms | 40 ms |
| --- | --- | --- | --- | --- | --- |
| 1 | 535, 599 | 532, 594 | 530, 590 | 529, 588 | 528, 587 |
| 3 | 15, 26 | 10, 18 | 6, 12 | 5, 8 | 4, 6 |
| 4 | 15, 26 | 6, 14 | 3, 7 | 1.5, 3.4 | 0.4, 0.4 |

So other traffic on the channel matters most: a large download at home will be heard as gaps, unless the delay is longer.

Not tested yet: greater distances, walls, more than two speakers.

## The codec

`firmware/main/link_codec.c` (over the router it is for speakers that are [hard to reach](sync.md#how-a-leader-does-it-groupc)): 5 ms of stereo at 48 kHz in 230 bytes (about 370 kbit/s), so that four copies of every
piece fit into packets of 950 bytes. Plain C, float, tested on a PC with `firmware/test/codec_test.c`.

- MDCT of 240 samples with 120 samples of overlap: 5 ms plus 2.5 ms of delay. At 44.1 kHz a packet is 5.4 ms.
- Every packet stands alone. A lost one is replaced by going on with the most similar stretch of the last 25 ms, and all is
  as before 7.5 ms later. That is why nothing is predicted from the packet before, which would save bits.
- 24 bands with a step size each, left/right or middle/side per band, a range coder whose tables follow from the neighbours'
  sizes. The encoder looks for the finest steps that fit, starting from the last packet's. Nothing above 20 kHz is sent.

Time on an S3 (one core, while it follows a group), per 5 ms: encoding 0.8 ms at best, 1.1 on average; decoding 0.5 and
0.6; filling a gap 1.2 to 2.3. The code is in internal RAM (10 KB), else it takes 40 % longer.

Compared with Opus (libopus, 5 ms, low delay, the same 230 bytes) in the noise by frequency, on 13 pieces of 15 to 20 s:
total noise 27 to 53 dB below the music, Opus 25 to 32. On eight pieces from a line-in it is lower in nearly every band by 0 to 10 dB. On dense, loud
music it is lower at the bottom, but 1 to 5 dB higher than Opus's from 500 Hz up in the worst piece. These are measurements, not a
listening test.

A blind test with the user on 2026-12-28 (original against codec, 9 pieces): in 10 rounds with this codec the answer was "can't tell"
every time; with Opus 11 of 13 times, and right twice.

## Low delay for a group's line-in and USB

Works on two S3-PRO since 2026-12-28. Off by default: **Low delay** on the group's card in the app and on the website, or
`POST /api/group?low=1` on the leader. It belongs to the group: the others learn it from HELLO and keep it if one of them leads later.

- Only line-in and USB, the sources for which it matters (`cfg.direct` and `cfg.low` in `audio.h`). Reports and the rest stay on the
  router. DLNA and AirPlay have seconds of buffer of their own; the phone's sound has 80 ms of Android's and would go through the air twice.
- USB keeps its 50 ms of buffer (`LOW_MARGIN_MS`), as without a group, because the computer has a clock of its own. Its pieces are sent as
  soon as they arrive, so they have 25 ms more time than line-in's.
- The leader sends a beacon every 500 ms, and the others say in their reports whether they hear it (`direct`). When all that are there have
  heard it for two seconds, the next line-in goes directly (`FMT_CODED`, `P_DIRECT`): 25 ms of lead instead of 200, no margin in the buffer,
  and the followers render into the buffer played next. The phone cannot do it: with it in the group all stays on the router.
- If somebody no longer hears it, or loses more than 5 % of the pieces for four seconds, line-in goes over the router again, for a minute at least.
- The questions about the time go directly as well while beacons arrive. Over the router they took longer and unevenly while the direct
  packets kept the channel busy, and after 15 s the followers were off by up to 2.6 ms and started again and again.
- Only beacons and sound count as a sign that the direct way is open, not the answers to these questions. Until 2026-12-28 they did, and
  after switching off the others went on asking, and the leader answering, for good (`lowoff` in `group_test.py`).
- Raw packets next to the group's full stream over the router, two S3-PRO, 8 minutes: 110,000 from the leader and 33,000 from the other
  speaker, the network stayed up. 31 times on and off during line-in as well.
- The largest output delay in the group comes on top.
- `heard_ms` in `/status` is the delay as measured while it plays, without the converters (about 1 ms) and what a computer keeps itself.
- Memory: 10 KB of internal RAM while off, 25 to 30 while on.
- Open: after the output has skipped something, line-in may stay up to 30 ms later (`EXTRA_MS` in `linein.c`).

Measured with two speakers in one home, twice three to four minutes at 44.1 kHz: 57 to 63 ms from the input to the output
(`linein.delay_ms`) instead of 281 to 287; the follower within 0.02 ms of its time in one run and 0.08 ms in the other, by its own
reckoning; no restarts, no underruns; 10 of 33,000 and 24 of 39,000 pieces made up. Not tried: greater distances, more than two
speakers, a Wi-Fi under heavy load.

USB from a Linux computer, 3.5 minutes at 48 kHz and half a minute at 44.1: 48 ms in the buffer instead of 248, so about 85 ms with the
output's own 33 instead of 280; followers within 0.06 ms, no underruns, no restarts, 10 of 38,000 pieces made up, 8 of them at the start.
A made-up computer that ignores the feedback and is 80 ppm too fast: the same (the leader's DAC follows it).
