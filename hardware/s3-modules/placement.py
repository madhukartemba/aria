#!/usr/bin/env python3
"""preview/placement.png: the board with and without its modules, with labels. The front edge is at the bottom, as somebody
in front of the device sees it. Needs Pillow."""
import os
import subprocess
import pcbnew
from PIL import Image, ImageDraw, ImageFont
import design as D

N = "aria-modules"
SIZE, ZOOM = (1400, 1300), 0.92
MARGIN = 270
FACE = next((p for p in ("/System/Library/Fonts/Helvetica.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf") if os.path.exists(p)), None)


def render(board, picture):
    subprocess.run(["kicad-cli", "pcb", "render", "--side", "top", "--background", "opaque", "--rotate", "0,0,180", "--zoom", str(ZOOM),
                    "-w", str(SIZE[0]), "--height", str(SIZE[1]), "-o", picture, board], check=True, stdout=subprocess.DEVNULL)


b = pcbnew.LoadBoard(N + ".kicad_pcb")
for f in b.GetFootprints():
    if D.PARTS.get(f.GetReference(), {}).get("kind") == "MODULE":
        f.Models().clear()
pcbnew.SaveBoard(N + "-bare.kicad_pcb", b)          # beside the board, so that it finds the shapes
render(N + ".kicad_pcb", "out/top.png")
render(N + "-bare.kicad_pcb", "out/top-bare.png")
for end in ("pcb", "pro", "prl"):
    if os.path.exists(f"{N}-bare.kicad_{end}"):
        os.remove(f"{N}-bare.kicad_{end}")


def scale(img):
    """Pixels per mm, from the board's left and right edge half way up."""
    y = img.height // 2
    # the board is darker than the background
    dark = [x for x in range(img.width) if sum(img.getpixel((x, y))) < 450]
    return (dark[-1] - dark[0]) / D.BOARD_W


def middle(ref):
    x1, y1, x2, y2 = D.box(ref)
    return (x1 + x2) / 2, (y1 + y2) / 2


def picture(name, title, labels):
    img = Image.open(name).convert("RGB")
    s = scale(img)
    out = Image.new("RGB", (img.width + 2 * MARGIN, img.height + 130), "white")
    out.paste(img, (MARGIN, 70))
    d = ImageDraw.Draw(out)
    font = lambda size: ImageFont.truetype(FACE, size) if FACE else ImageFont.load_default()
    at = lambda x, y: (MARGIN + img.width / 2 - (x - D.BOARD_W / 2) * s, 70 + img.height / 2 - (y - D.BOARD_H / 2) * s)
    for text, spot, side, y in labels:
        px, py = at(*spot)
        ty = at(0, y)[1]
        x = MARGIN + 40 if side == "left" else MARGIN + img.width - 40
        d.line([(x, ty), (px, py)], fill="#ffb000", width=4)
        d.ellipse([px - 8, py - 8, px + 8, py + 8], fill="#ffb000")
        d.multiline_text((x - 10 if side == "left" else x + 10, ty), text, font=font(27), fill="#111", anchor="rm" if side == "left" else "lm",
                         align="right" if side == "left" else "left", spacing=4)
    d.text((out.width / 2, 36), title, font=font(34), fill="#111", anchor="mm")
    d.text((out.width / 2, out.height - 30), f"FRONT      {D.BOARD_W:g} x {D.BOARD_H:g} mm", font=font(30), fill="#111", anchor="mm")
    return out


jack = lambda ref: (D.PARTS[ref]["at"][0], D.BOARD_H - 5)
back = D.BOARD_H
modules = picture("out/top.png", "With the modules", [
    ("Line-out", jack("J6"), "left", back - 4), ("Line-in", jack("J7"), "left", back - 11), ("DAC\nPCM5102", (75, 61), "left", 61), ("ADC\nPCM1808", (60, 44), "left", 45),
    ("ESP32\nin sockets\n(Bluetooth)", (76, 24), "left", 30), ("Display", middle("J3"), "left", 8), ("Light sensor\nGY-302", (33.1, 7.5), "left", 16.5),
    ("USB-C: UART", (22.5, back - 3), "right", back - 3.5), ("USB-C: PROG\n(power, USB sound)", (11, back - 4), "right", back - 9), ("Optical out\n(red LED)", (D.OPTICAL_X, back - 10), "right", back - 18),
    ("100 Ω", middle("R1"), "right", back - 26), ("S3-PRO", (10, 53), "right", 53), ("100 Ω", middle("R2"), "right", 36.5), ("Touch board,\n2 plugs", middle("J2"), "right", 11), ("", middle("J1"), "right", 11),
    ("White LED", middle("J4"), "right", 2.5), ("Pad for the\nESP32's GPIO 0", middle("J5"), "left", 0)])
bare = picture("out/top-bare.png", "Without them", [("Screw holes", D.HOLES[0], "right", 80), ("", D.HOLES[1], "right", 80)])
both = Image.new("RGB", (modules.width + bare.width, modules.height), "white")
both.paste(modules, (0, 0)); both.paste(bare, (modules.width, 0))
os.makedirs("preview", exist_ok=True)
both.resize((both.width * 2 // 3, both.height * 2 // 3), Image.LANCZOS).save("preview/placement.png", optimize=True)
