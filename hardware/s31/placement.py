#!/usr/bin/env python3
"""Labels on the picture of the placement: out/top.png -> preview/placement.png. The front edge is at the bottom, as somebody in front of the device sees it.
Needs Pillow (KiCad's own Python has it)."""
import os
from PIL import Image, ImageDraw, ImageFont
import design as D

img = Image.open("out/top.png").convert("RGB")
S = img.width / 1400 * 21.1                       # pixels per mm at build.sh's picture size and zoom
M = 250                                            # margin for the labels
out = Image.new("RGB", (img.width + 2 * M, img.height + 60), "white")
out.paste(img, (M, 0))
d = ImageDraw.Draw(out)
face = next((p for p in ("/System/Library/Fonts/Helvetica.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf") if os.path.exists(p)), None)
font = lambda size: ImageFont.truetype(face, size) if face else ImageFont.load_default()
at = lambda x, y: (M + img.width / 2 - (x - D.W / 2) * S, img.height * 0.5 + 4 - (y - D.H / 2) * S)
part = lambda ref: D.PARTS[ref].get("at") or D.PARTS[ref]["near"]


def label(text, spot, side, y):
    """A line from a place on the board to its name in the margin."""
    px, py = at(*spot)
    ty = at(0, y)[1]
    x = M - 12 if side == "left" else M + img.width + 12
    d.line([(x, ty), (px, py)], fill="#ffb000", width=3)
    d.ellipse([px - 6, py - 6, px + 6, py + 6], fill="#ffb000")
    d.multiline_text((x - 6 if side == "left" else x + 6, ty), text, font=font(25), fill="#111", anchor="rm" if side == "left" else "lm", align="right" if side == "left" else "left", spacing=4)


# left and right as seen by somebody in front: small x is on the right
for text, ref, y in (("Line-out light", "D29", 63), ("Line-out", "J6", 58), ("Line-in", "J7", 52), ("Touch, 6 springs", "SW6", 40), ("RESET", "SW1", 34), ("BOOT", "SW2", 37), ("DAC", "U4", 29), ("ADC", "U3", 23.5), ("Quiet 3.3 V\nfor audio", "U7", 17), ("Microphone", "U9", 8), ("Knob (wires)", "J9", 2)):
    x0, y0 = part(ref)[:2]
    label(text, (x0, y0 - 4) if ref in ("J6", "J7") else (x0, y0), "left", y)
for text, spot, y in (("Power light (RGB)", (6.9, 62.5), 65), ("USB-C", (14.15, 60), 61), ("Line-in light", (26.15, 61.75), 55), ("Serial (debug)", (3, 48), 49), ("Power converter", (22.8, 46.2), 43), ("ESP32-S31", (12, 26), 30), ("Antenna\nin its cut-out", (3, 24), 22),
                      ("Display\n(lies on top)", (30, 9), 14), ("Light sensor", (1.9, 8), 8), ("3 RGB lights", (6.75, 1.5), 2)):
    label(text, spot, "right", y)
d.text((out.width / 2, img.height + 30), f"FRONT      {D.W:g} x {D.H:g} mm", font=font(27), fill="#111", anchor="mm")
os.makedirs("preview", exist_ok=True)
out.save("preview/placement.png", optimize=True)
