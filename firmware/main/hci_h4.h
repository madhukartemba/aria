#pragma once

// Finds the packets in what a Bluetooth controller sends over a serial line (HCI "H4"), and tells it which frequencies Wi-Fi
// uses. Plain C: bt_radio.c feeds it, test/radio_test.c tests it.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define H4_ACL      2
#define H4_EVENT    4
#define H4_MAX      (5 + 1021)           // the longest packet of Classic Bluetooth, with its type in front

typedef struct {
    uint8_t packet[H4_MAX];
    size_t len;
    bool broken;                         // nonsense came in: only a new start of both sides helps
} h4_t;

// How many bytes are missing until the packet is complete or its length is known; 0 = complete
static inline size_t h4_missing(const h4_t *h)
{
    const size_t head = !h->len ? 1 : h->packet[0] == H4_ACL ? 5 : 3;
    if (h->len < head) return head - h->len;
    const size_t all = head + (h->packet[0] == H4_ACL ? h->packet[3] | h->packet[4] << 8 : h->packet[2]);
    return all - h->len;
}

// Takes some bytes, returns how many. A complete packet has to be used and h->len set to 0 before the next call.
static inline size_t h4_feed(h4_t *h, const uint8_t *data, size_t len)
{
    size_t used = 0;
    while (used < len && !h->broken) {
        const size_t missing = h4_missing(h);
        if (!missing) break;
        const size_t n = missing < len - used ? missing : len - used;
        memcpy(h->packet + h->len, data + used, n);
        h->len += n;
        used += n;
        if (h->packet[0] != H4_ACL && h->packet[0] != H4_EVENT) h->broken = true;
        else if (h->len == 5 && h->packet[0] == H4_ACL && (h->packet[3] | h->packet[4] << 8) > H4_MAX - 5) h->broken = true;
    }
    return used;
}

// The 79 channels of Bluetooth, one bit each, without those of the Wi-Fi beside it: the two radios do not know of each other.
// second: 0, or 1 / -1 if a 40 MHz Wi-Fi uses the channel above / below as well. false: nothing to avoid.
static inline bool afh_channels(int wifi, int second, uint8_t map[10])
{
    memset(map, 0xff, 10);
    map[9] = 0x7f;
    if (wifi < 1 || wifi > 13) return false;
    const int middle = 2407 + 5 * wifi, low = middle - 11 - (second < 0 ? 20 : 0), high = middle + 11 + (second > 0 ? 20 : 0);
    for (int k = 0; k < 79; k++) {
        if (2402 + k >= low && 2402 + k <= high) map[k / 8] &= ~(1 << (k & 7));
    }
    return true;
}
