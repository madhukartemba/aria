#!/usr/bin/env python3
"""Draws icon-180.png and icon-512.png (the same design as icon.svg) without any
imaging library: a violet-to-pink diagonal gradient with four white rounded bars."""
import struct, sys, zlib, os

A, B = (0x7c, 0x5c, 0xff), (0xff, 0x5c, 0x9a)
BARS = [(120, 208, 44, 96), (194, 144, 44, 224), (268, 184, 44, 144), (342, 112, 44, 288)]  # in 512 units

def inside_bar(x, y):
    for bx, by, bw, bh in BARS:
        r = bw / 2
        if bx <= x <= bx + bw and by <= y <= by + bh:
            cy = min(max(y, by + r), by + bh - r)
            if (x - (bx + r)) ** 2 + (y - cy) ** 2 <= r * r:
                return True
    return False

def png(size, path, ss=3):
    rows = []
    k = 512 / size
    for py in range(size):
        row = bytearray([0])
        for px in range(size):
            t = (px + py) / (2 * size)
            base = [A[i] + (B[i] - A[i]) * t for i in range(3)]
            cov = 0
            for sy in range(ss):
                for sx in range(ss):
                    cov += inside_bar((px + (sx + .5) / ss) * k, (py + (sy + .5) / ss) * k)
            c = cov / (ss * ss)
            row += bytes(round(base[i] + (255 - base[i]) * c) for i in range(3))
        rows.append(bytes(row))
    raw = b"".join(rows)
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) \
        + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    open(path, "wb").write(data)
    print(path, len(data), "bytes")

here = os.path.dirname(os.path.abspath(__file__))
for s in (180, 512):
    png(s, os.path.join(here, f"icon-{s}.png"))
