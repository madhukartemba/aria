#!/usr/bin/env python3
"""Puts the board drawing on an A4 page at true size, with a scale to check the printer."""
import re, sys

svg = open(sys.argv[1]).read()
svg = svg[svg.index("<svg"):]
w, h = (float(re.search(k + r'="([\d.]+)mm"', svg)[1]) for k in ("width", "height"))
x, y = (210 - w) / 2, 40
svg = re.sub(r"<svg([^>]*)>", lambda m: "<svg" + re.sub(r'(width|height)="([\d.]+)mm"', r'\1="\2"', m[1]) + f' x="{x}" y="{y}" overflow="visible">', svg, count=1)
marks = "".join(f'<path d="M{55 + i * 10} {y + h + 22} v{-4 if i % 5 == 0 else -2.5}" stroke="black" stroke-width="0.2"/>' for i in range(11))
text = lambda ty, t, s=4: f'<text x="105" y="{ty}" font-size="{s}" text-anchor="middle" font-family="sans-serif">{t}</text>'
open(sys.argv[2], "w").write(
    '<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="210mm" height="297mm" viewBox="0 0 210 297">'
    '<rect width="210" height="297" fill="white"/>'
    + text(16, "Aria carrier board, true size", 6) + text(24, "Print at 100 % (not &quot;fit to page&quot;), then lay the real modules on it") + svg +
    f'<path d="M55 {y + h + 22} h100" stroke="black" stroke-width="0.3"/>' + marks + text(y + h + 28, "This line must be exactly 100 mm long") +
    text(y + h + 40, "Check: every pin row lands on its holes. S3-PRO and ESP32: the outer or the inner row of the pair.") +
    text(y + h + 46, "The USB end of the S3-PRO should be level with the bottom edge.") + "</svg>")
