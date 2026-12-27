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
