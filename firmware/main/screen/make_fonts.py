#!/usr/bin/env python3
"""Makes fonts.h, the display's pixel fonts, from Outfit, and Inter for letters that Outfit lacks (Greek, Cyrillic). Both are under the
SIL Open Font License. FreeType's autohinter puts the stems on whole pixels, or they would look ragged without grey levels.

    pip install freetype-py
    ./make_fonts.py <folder with Outfit.ttf and Inter.ttf>

The two files are the variable fonts from https://github.com/google/fonts (ofl/outfit, ofl/inter), renamed."""
import os
import sys
import freetype as ft

TEXT = [*range(0x20, 0x7F), *range(0xA0, 0x180), *range(0x386, 0x3CF), *range(0x400, 0x460), 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D,
        0x2022, 0x2026, 0x20AC, 0x2122]
# name, size, weight, characters, bits per column, rows above the baseline
FONTS = [("small", 11, 450, TEXT, 16, 12), ("bold", 13, 600, TEXT, 32, 16), ("big", 26, 600, [ord(c) for c in "0123456789"], 32, 20)]


def load(name, size, weight):
    face = ft.Face(os.path.join(sys.argv[1], name + ".ttf"))
    axes = face.get_variation_info().axes
    face.set_var_design_coords([weight if a.tag == "wght" else min(max(size, a.minimum), a.maximum) if a.tag == "opsz" else a.default for a in axes])
    face.set_pixel_sizes(0, size)
    return face


out = ["// Made by make_fonts.py from Outfit and Inter (SIL Open Font License 1.1). Do not edit.", "#pragma once", ""]
for name, size, weight, chars, bits, baseline in FONTS:
    faces, cols, glyphs, cut = [load(n, size, weight) for n in ("Outfit", "Inter")], [], [], []
    for c in chars:
        face = next((f for f in faces if f.get_char_index(c)), None)
        if not face:
            continue
        face.load_char(chr(c), ft.FT_LOAD_RENDER | ft.FT_LOAD_TARGET_MONO | ft.FT_LOAD_FORCE_AUTOHINT)
        g, b = face.glyph, face.glyph.bitmap
        glyphs.append((c, len(cols), g.bitmap_left if b.width else 0, b.width, (g.advance.x >> 6) + (c == 0x20)))   # Outfit's space is narrow
        for x in range(b.width):
            v = 0
            for y in range(b.rows):
                row = baseline - g.bitmap_top + y
                if b.buffer[y * b.pitch + x // 8] >> (7 - x % 8) & 1:
                    if 0 <= row < bits: v |= 1 << row
                    else: cut.append(chr(c))
            cols.append(v)
    out.append(f"static const uint{bits}_t {name}_cols[] = {{")
    out += ["    " + ",".join(f"0x{v:x}" for v in cols[i:i + 24]) + "," for i in range(0, len(cols), 24)] + ["};"]
    out.append(f"static const glyph_t {name}_glyphs[] = {{   // code, first column, left, width, advance")
    out += ["    " + " ".join("{%d,%d,%d,%d,%d}," % g for g in glyphs[i:i + 8]) for i in range(0, len(glyphs), 8)] + ["};"]
    out.append(f"static const font_t {name.upper()} = {{ .glyphs = {name}_glyphs, .count = {len(glyphs)}, .cols{bits} = {name}_cols, .baseline = {baseline} }};\n")
    print(name, "glyphs", len(glyphs), "bytes", len(cols) * bits // 8 + 8 * len(glyphs), "cut off:", "".join(sorted(set(cut))) or "none")
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "fonts.h"), "w").write("\n".join(out))
