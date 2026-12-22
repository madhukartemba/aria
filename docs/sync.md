# Playing in time on several Arias

One device, the **leader**, sends audio with the time at which each packet is to be
heard. The **followers** know the leader's clock and play every packet at its time. All of
it goes through the home router.

State: the follower is part of the firmware. The only leader so far is a computer running
`tools/sync.py`. An Aria that leads (with Bluetooth, line-in or AirPlay as its source) and
a way to group speakers in the web app are still to come.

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

## Measured (one speaker, computer as leader)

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
| 1 HELLO | to follower | As AUDIO, without samples: lets followers learn the clock before the audio |
| 2 AUDIO | to follower | seq u32 (from 0), rate u32, frames u16, format u8 (1 = s16, 2 = s24), flags u8 (bit 0: sent again), play_at i64, samples (stereo) |
| 3 END | to follower | seq u32: one past the last packet; 0 = stop now |
| 4 TIME_REQ | to leader | t1 i64 |
| 5 TIME_RESP | to follower | t1, t2 (request received), t3 (answer sent), i64 each |
| 6 RESEND | to leader | seq u32, mask u64: bit n asks for seq + n |
| 7 REPORT | to leader | state and statistics once a second, see `report_t` in `sync.c` |
| 8 PROBE | to leader | at i64: when a click left the chip (development builds) |

- Times are microseconds on the leader's clock, which may start anywhere but must not jump.
- `frames` is the same for the whole session (at least 64) and the samples are at most
  1440 bytes: 352 frames for s16, 240 for s24. Rates from 32 to 96 kHz.
- Send 200 ms ahead. A follower holds 512 packets, 1.3 s at 96 kHz/24-bit.
- A new session replaces the old one. A follower gives up 3 s after the last packet.
