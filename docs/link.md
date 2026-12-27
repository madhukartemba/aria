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

Not tested yet: larger packets (four copies of 350 kbit/s need about 900 bytes instead of 250), greater distances,
walls, more than two speakers.
