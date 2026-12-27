#include "radio_flash.h"

#include <string.h>

#define END         0xc0       // SLIP
#define ESC         0xdb
#define ESC_END     0xdc
#define ESC_ESC     0xdd

#define SYNC        0x08
#define WRITE_REG   0x09
#define READ_REG    0x0a
#define SET_PARAMS  0x0b
#define ATTACH      0x0d
#define DEFL_BEGIN  0x10
#define DEFL_DATA   0x11
#define MD5         0x13

#define OFFSET      0x1000     // where an ESP32 starts reading
#define BLOCK       0x400
#define FLASH_BYTES (4 << 20)
#define TRIES       3

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) p[i] = v >> (8 * i);
}

static void send(const radio_port_t *port, uint8_t op, const uint8_t *head, size_t head_len, const uint8_t *data, size_t len)
{
    uint8_t out[128], first[8] = {0, op, (head_len + len) & 255, (head_len + len) >> 8};
    uint32_t sum = 0xef;
    for (size_t i = 0; i < len; i++) sum ^= data[i];
    put32(first + 4, len ? sum : 0);
    const struct { const uint8_t *p; size_t n; } part[] = {{first, 8}, {head, head_len}, {data, len}};
    size_t n = 0;
    out[n++] = END;
    for (int k = 0; k < 3; k++) {
        for (size_t i = 0; i < part[k].n; i++) {
            if (n > sizeof(out) - 3) port->write(out, n), n = 0;
            const uint8_t b = part[k].p[i];
            if (b == END || b == ESC) out[n++] = ESC, out[n++] = b == END ? ESC_END : ESC_ESC;
            else out[n++] = b;
        }
    }
    out[n++] = END;
    port->write(out, n);
}

// The answer to `op`: its data in `out`, NULL if not wanted. What the ESP32 says besides is skipped.
// want = VALUE: not the data, but the four bytes for them in the head, where a register's value comes.
#define VALUE SIZE_MAX
static bool answer(const radio_port_t *port, uint8_t op, uint8_t *out, size_t want, uint32_t ms)
{
    uint8_t p[64], b;
    size_t n = 0;
    bool inside = false, esc = false;
    // Ends for sure, whatever comes in: a loader's answer is short
    for (int bytes = 0; bytes < 4096 && port->read(&b, 1, ms) == 1; bytes++) {
        if (b == END) {
            // Four bytes of result at the end, the first one 0 = good
            if (inside && n >= 12 && p[0] == 1 && p[1] == op && (size_t)(p[2] | p[3] << 8) == n - 8) {
                if (p[n - 4]) return false;
                if (want == VALUE) {
                    memcpy(out, p + 4, 4);
                    return true;
                }
                if (want && n - 12 < want) return false;
                if (want) memcpy(out, p + 8, want);
                return true;
            }
            inside = true;
            n = 0;
            esc = false;
        } else if (inside) {
            if (b == ESC && !esc) {
                esc = true;
                continue;
            }
            if (esc) b = b == ESC_END ? END : ESC;
            esc = false;
            if (n < sizeof(p)) p[n++] = b;
            else inside = false;       // not an answer
        }
    }
    return false;
}

static bool command(const radio_port_t *port, uint8_t op, const uint32_t *words, int count, uint8_t *out, size_t want, uint32_t ms)
{
    uint8_t head[24];
    for (int i = 0; i < count; i++) put32(head + 4 * i, words[i]);
    send(port, op, head, 4 * count, NULL, 0);
    return answer(port, op, out, want, ms);
}

bool radio_sync(const radio_port_t *port)
{
    uint8_t head[36] = {7, 7, 0x12, 0x20}, rest[64];
    memset(head + 4, 0x55, 32);
    for (int i = 0; i < 10; i++) {
        send(port, SYNC, head, sizeof(head), NULL, 0);
        if (answer(port, SYNC, NULL, 0, 100)) {
            while (port->read(rest, sizeof(rest), 100) > 0) {}   // it answers eight times
            return true;
        }
    }
    return false;
}

bool radio_write_reg(const radio_port_t *port, uint32_t address, uint32_t value)
{
    const uint32_t words[] = {address, value, 0xffffffff, 0};
    return command(port, WRITE_REG, words, 4, NULL, 0, 500);
}

bool radio_read_reg(const radio_port_t *port, uint32_t address, uint32_t *value)
{
    uint8_t v[4];
    if (!command(port, READ_REG, &address, 1, v, VALUE, 500)) return false;
    *value = v[0] | v[1] << 8 | v[2] << 16 | (uint32_t)v[3] << 24;
    return true;
}

static bool same(const radio_port_t *port, const radio_image_t *image)
{
    char md5[32];
    const uint32_t what[] = {OFFSET, image->size, 0, 0};
    return command(port, MD5, what, 4, (uint8_t *)md5, sizeof(md5), 10000) && !memcmp(md5, image->md5, sizeof(md5));
}

radio_flash_t radio_flash(const radio_port_t *port, const radio_image_t *image, void (*step)(int percent))
{
    if (!radio_sync(port)) return RADIO_NO_LOADER;
    const uint32_t attach[] = {0, 0}, params[] = {0, FLASH_BYTES, 0x10000, 0x1000, 0x100, 0xffff};
    if (!command(port, ATTACH, attach, 2, NULL, 0, 3000) || !command(port, SET_PARAMS, params, 6, NULL, 0, 3000)) return RADIO_FLASH_FAILED;
    if (same(port, image)) return RADIO_WAS_THERE;

    const uint32_t blocks = (image->packed + BLOCK - 1) / BLOCK;
    for (int turn = 0; turn < TRIES; turn++) {
        // It clears everything now, which takes seconds
        const uint32_t begin[] = {(image->size + BLOCK - 1) / BLOCK * BLOCK, blocks, BLOCK, OFFSET};
        if (!command(port, DEFL_BEGIN, begin, 4, NULL, 0, 30000)) continue;
        uint32_t i = 0;
        for (; i < blocks; i++) {
            const uint32_t at = i * BLOCK, len = image->packed - at < BLOCK ? image->packed - at : BLOCK;
            uint8_t head[16] = {0};
            put32(head, len);
            put32(head + 4, i);
            // Not sent twice: a second time the same block would confuse the unpacking, so rather all over again
            send(port, DEFL_DATA, head, sizeof(head), image->data + at, len);
            if (!answer(port, DEFL_DATA, NULL, 0, 5000)) break;
            if (step) step((i + 1) * 100 / blocks);
        }
        if (i == blocks && same(port, image)) return RADIO_FLASHED;
    }
    return RADIO_FLASH_FAILED;
}
