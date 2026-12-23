#!/usr/bin/env python3
"""Makes an animated GIF from the pictures of screen_preview.c: screen_preview.py /tmp/screen.raw /tmp/screen.gif (needs Pillow)"""
import struct, sys
from PIL import Image

W, H, SCALE, EVERY = 128, 32, 4, 2      # every 2nd picture: GIFs cannot do 60 per second
raw = open(sys.argv[1], "rb").read()
pictures = []
for i in range(0, len(raw), 4 * W * EVERY):
    cols = struct.unpack(f"<{W}I", raw[i:i + 4 * W])
    im = Image.new("P", (W, H)); im.putpalette([8, 10, 14, 235, 245, 255])
    im.putdata([cols[x] >> y & 1 for y in range(H) for x in range(W)])
    pictures.append(im.resize((W * SCALE, H * SCALE), Image.NEAREST))
pictures[0].save(sys.argv[2], save_all=True, append_images=pictures[1:], duration=33, loop=0, optimize=False)
print(len(pictures), "pictures")
