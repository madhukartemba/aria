"""Simple 3D shapes of the modules and parts: for KiCad's pictures (aria.3dshapes/*.wrl). The case has its own (case/source/).

Good enough to see what goes where and to find collisions, no more. Heights marked MEASURE in design.py are guesses from photos.
A shape is (kind, colour, x1, y1, z1, x2, y2, z2) in the footprint's own coordinates, z up from the top of the board.
kind: box, or a cylinder lying in that box along y ("cyly") or standing in it ("cylz").
"""
import math
import os
import design as D

GREEN, PURPLE, BLACK, METAL, WHITE, RED, TAN, DARK = (
    (.05, .35, .2), (.35, .12, .45), (.08, .08, .09), (.72, .73, .75), (.93, .92, .87), (.9, .12, .1), (.8, .68, .48), (.13, .13, .15))
GAP, PCB = 2.5, 1.6                        # plastic strip of the pins; thickness of a module's board


def strips(pads, z1=0, z2=GAP):
    """The plastic of the pin strips: one box for each row or column of pads."""
    out, left = [], [p[2:4] for p in pads]
    while left:
        x, y = left[0]
        col, line = [p for p in left if p[0] == x], [p for p in left if p[1] == y]
        run = col if len(col) >= len(line) else line
        left = [p for p in left if p not in run]
        xs, ys = [p[0] for p in run], [p[1] for p in run]
        out.append(("box", BLACK, min(xs) - 1.27, min(ys) - 1.27, z1, max(xs) + 1.27, max(ys) + 1.27, z2))
    return out


T = GAP + PCB                              # top of a module's board that is soldered in
E = D.SOCKET_HEIGHT + PCB                  # top of the ESP32's board, in sockets
b, e, a, d = (m["body"] for m in (D.S3, D.ESP, D.ADC, D.DAC))
SHAPES = {
    "S3_PRO": strips(D.S3["pads"]) + [
        ("box", GREEN, b[0], -1.6, GAP, b[2], b[3] - 0.9, T),
        ("box", DARK, 3.7, b[1], T, 21.7, 18.3, T + 0.8), ("box", METAL, 4.7, -1.0, T + 0.8, 20.7, 17.0, T + 3.1),
        ("box", METAL, 12.7 - 5.7 - 4.5, b[3] - 7.3, T, 12.7 - 5.7 + 4.5, b[3], T + 3.2), ("box", METAL, 12.7 + 5.7 - 4.5, b[3] - 7.3, T, 12.7 + 5.7 + 4.5, b[3], T + 3.2)],
    "ESP32_30PIN": strips(D.ESP["pads"], 0, 8.5) + strips(D.ESP["pads"], 8.5, D.SOCKET_HEIGHT) + [
        ("box", DARK, e[0], e[1], D.SOCKET_HEIGHT, e[2] - 0.5, e[3], E),
        ("box", DARK, -19.7, 3.7, E, e[2], 21.7, E + 0.8), ("box", METAL, -18.5, 4.7, E + 0.8, -1.5, 20.7, E + 3.1),
        ("box", METAL, e[0], 8.2, E, e[0] + 7.3, 17.2, E + 3.2)],
    "PCM1808_MODULE": strips(D.ADC["pads"]) + [
        ("box", PURPLE, *a[:2], GAP, *a[2:], T), ("box", BLACK, -11, -3, T, -5.5, 3, T + 1.2),
        ("cylz", DARK, -21, -4, T, -14.7, 2.3, D.ADC["height"]), ("cylz", DARK, -1.5, -9, T, 4.8, -2.7, D.ADC["height"]), ("cylz", DARK, -1.5, 2, T, 4.8, 8.3, D.ADC["height"])],
    "GY_PCM5102": strips(D.DAC["pads"]) + [
        ("box", PURPLE, *d[:2], GAP, *d[2:], T), ("box", BLACK, 5, -14, T, 9.5, -7.5, T + 1.2),
        ("box", DARK, 5.0, -29.5, T, d[2], -23.3, D.DAC["height"]), ("box", DARK, d[2], -28.9, T + 0.4, d[2] + D.DAC_JACK, -23.9, D.DAC["height"] - 0.2)],
    "GY_302": strips(D.LIGHT["pads"]) + [
        ("box", (.1, .25, .65), *D.LIGHT["body"][:2], GAP, *D.LIGHT["body"][2:], T), ("box", BLACK, D.LIGHT_SENSOR[0] - .8, D.LIGHT_SENSOR[1] - 1.5, T, D.LIGHT_SENSOR[0] + .8, D.LIGHT_SENSOR[1] + 1.5, T + 1),
        ("box", DARK, -5, .5, T, -3.6, 3.4, T + 1.4)],
    "PJ-324M": [("box", BLACK, D.JACK_BODY[0], 0, 0, D.JACK_BODY[2], D.JACK_BODY[3], 6.0),
                ("cyly", METAL, -3, -D.JACK_BARREL, D.JACK_AXIS - 3, 3, 0, D.JACK_AXIS + 3)],
}
OPTICAL_AXIS = T + 1.6                     # middle of the red LED and of the optical plug above the board, level with the USB ports; the case sets it
_tip = D.OPTICAL_LEGS - 7.83               # the LED's tip, seen from its legs (as in the case for hardware/s31)
WHITE_AXIS = 6.4                           # the same for the white LED: half the height of the case. The case puts the display level with it


def led(color, axis):
    """Legs bent by 90 degrees, tip along +y."""
    return [("cyly", color, -0.23, 2.0, axis - 1.5, 2.77, _tip, axis + 1.5), ("cyly", color, -0.63, 1.0, axis - 1.9, 3.17, 2.0, axis + 1.9)] + [
        ("box", METAL, x - .25, -.25, 0, x + .25, .25, axis + .25) for x in (0, 2.54)] + [
        ("box", METAL, x - .25, 0, axis - .25, x + .25, 1.0, axis + .25) for x in (0, 2.54)]


SHAPES["LED_FLAT_3MM"], SHAPES["LED_WHITE"] = led(RED, OPTICAL_AXIS), led(WHITE, WHITE_AXIS)
for n in (2, 4):
    w = 2 * (n - 1)
    SHAPES[f"JST_PH_B{n}B"] = [("box", WHITE, -1.95, -1.7, 0, w + 1.95, 2.8, 6.0), ("box", DARK, -1.4, -1.1, 5.9, w + 1.4, 2.2, 6.02)] + [
        ("box", METAL, 2 * i - .3, -.3, 6.0, 2 * i + .3, .3, 6.06) for i in range(n)]
SHAPES["R_Axial"] = [("box", TAN, .7, -1.2, .1, 6.92, 1.2, 2.5), ("box", METAL, -.3, -.3, 0, 7.92, .3, .8)]


def shape_of(part):
    """Name of a part's shape, or None."""
    name = part.get("shape", part["fp"].split(":")[1])
    return next((k for k in SHAPES if name.startswith(k)), None)


def write_wrl(folder="aria.3dshapes"):
    os.makedirs(folder, exist_ok=True)
    k = 1 / 2.54                           # KiCad reads VRML in tenths of an inch
    for name, shapes in SHAPES.items():
        out = ["#VRML V2.0 utf8"]
        for kind, c, x1, y1, z1, x2, y2, z2 in shapes:
            size = [(x2 - x1) * k, (y2 - y1) * k, (z2 - z1) * k]
            at = f"{(x1 + x2) / 2 * k:.4f} {-(y1 + y2) / 2 * k:.4f} {(z1 + z2) / 2 * k:.4f}"
            if kind == "box":
                geometry = f"Box {{ size {size[0]:.4f} {size[1]:.4f} {size[2]:.4f} }}"
            else:                          # KiCad leaves out VRML's cylinders: a prism with 20 sides
                n, r, h = 20, size[0] / 2, (size[1] if kind == "cyly" else size[2]) / 2
                ring = [(r * math.cos(2 * math.pi * i / n), r * math.sin(2 * math.pi * i / n)) for i in range(n)]
                pts = [(u, end, v) if kind == "cyly" else (u, v, end) for end in (-h, h) for u, v in ring]
                faces = [list(range(n)), list(range(n, 2 * n))] + [[i, (i + 1) % n, n + (i + 1) % n, n + i] for i in range(n)]
                geometry = ("IndexedFaceSet { solid FALSE coord Coordinate { point [ " + ", ".join("%.4f %.4f %.4f" % p for p in pts)
                            + " ] } coordIndex [ " + ", ".join(", ".join(map(str, f)) + ", -1" for f in faces) + " ] }")
            out.append(f"Transform {{ translation {at} children [ Shape {{ appearance Appearance {{ material Material {{ "
                       f"diffuseColor {c[0]} {c[1]} {c[2]} specularColor .2 .2 .2 shininess .3 }} }} geometry {geometry} }} ] }}")
        open(f"{folder}/{name}.wrl", "w").write("\n".join(out) + "\n")
