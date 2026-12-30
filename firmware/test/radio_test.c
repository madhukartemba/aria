// The parts of the ESP32 radio link that radio_test.py calls
#include "hci_h4.h"
#include "radio_flash.h"

int t_afh(int wifi, int second, uint8_t *map) { return afh_channels(wifi, second, map); }

// Feeds a stream in pieces; writes the packets it finds to out, each with two bytes of length. Returns the bytes written, -1 = broken.
int t_h4(const uint8_t *data, int len, const uint8_t *pieces, int pieces_n, uint8_t *out)
{
    static h4_t h;
    memset(&h, 0, sizeof(h));
    int written = 0;
    for (int at = 0, k = 0; at < len; k++) {
        int n = pieces[k % pieces_n];
        if (n > len - at) n = len - at;
        for (int used = 0; used < n;) {
            used += h4_feed(&h, data + at + used, n - used);
            if (h.broken) return -1;
            if (h4_missing(&h)) continue;
            out[written++] = h.len & 255;
            out[written++] = h.len >> 8;
            memcpy(out + written, h.packet, h.len);
            written += h.len;
            h.len = 0;
        }
        at += n;
    }
    return written;
}

// Notes the packets, each with its length in front, then lets all connections end. Returns the bytes of the events.
int t_links(const uint8_t *packets, int len, uint8_t *out)
{
    h4_links_t l = {0};
    int written = 0;
    for (int at = 0; at < len; at += 1 + packets[at]) h4_links_note(&l, packets + at + 1, packets[at]);
    while (h4_links_end(&l, out + written)) written += 7;
    return written;
}

int t_flash(void (*write)(const uint8_t *, size_t), int (*read)(uint8_t *, size_t, uint32_t), const void *image, void (*step)(int))
{
    const radio_port_t port = {write, read};
    return radio_flash(&port, image, step);
}

// 1 = what was written into a register comes back
int t_regs(void (*write)(const uint8_t *, size_t), int (*read)(uint8_t *, size_t, uint32_t))
{
    const radio_port_t port = {write, read};
    uint32_t v = 0;
    return radio_sync(&port) && radio_write_reg(&port, 0x3ff44008, 0xc0db00ff) && radio_read_reg(&port, 0x3ff44008, &v) && v == 0xc0db00ff;
}
