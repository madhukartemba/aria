#!/usr/bin/env python3
"""Draws icon-180.png and icon-512.png (the same design as icon.svg) and the phone app's icons for
Android 7 without any imaging library: ARIA in white on black as on the display (draw_boot() in
screen.c): thin lines, the A without its bar."""
import math, struct, sys, zlib, os

H, HALF = 90, 7.2       # height of the letters and half the width of a line, in 512 units
a = [(-.46, .5), (0, -.5), (.46, .5)]
r = [(0, .5), (0, -.5)] + [(.37 + .29 * math.sin(k * math.pi / 12), -.21 - .29 * math.cos(k * math.pi / 12)) for k in range(13)] + [(0, .08)]
LINES = [[(256 + (x + at) * H, 256 + y * H) for x, y in line]
         for at, line in ((-1.72, a), (-.64, r), (-.64, [(.36, .08), (.68, .5)]), (.64, [(0, .5), (0, -.5)]), (1.72, a))]
PARTS = [(*p, *q) for line in LINES for p, q in zip(line, line[1:])]

def inside(x, y):
    if abs(y - 256) > H / 2 + HALF or abs(x - 256) > 2.18 * H + HALF:
        return False
    for x1, y1, x2, y2 in PARTS:
        dx, dy = x2 - x1, y2 - y1
        t = min(max(((x - x1) * dx + (y - y1) * dy) / (dx * dx + dy * dy), 0), 1)
        if (x - x1 - t * dx) ** 2 + (y - y1 - t * dy) ** 2 <= HALF * HALF:
            return True
    return False

def png(size, path, ss=4):
    rows = []
    k = 512 / size
    for py in range(size):
        row = bytearray([0])
        for px in range(size):
            cov = 0
            for sy in range(ss):
                for sx in range(ss):
                    cov += inside((px + (sx + .5) / ss) * k, (py + (sy + .5) / ss) * k)
            row += bytes([round(255 * cov / (ss * ss))] * 3)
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
res = os.path.join(here, "../../../app/android/app/src/main/res")
for name, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
    png(s, os.path.join(res, f"mipmap-{name}", "ic_launcher.png"))
