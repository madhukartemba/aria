#!/usr/bin/env python3
"""case/parts.scad from design.py: the board with everything on it, for the case's pictures and its collision check.

In the case x runs to the right as seen from the front (the board's width minus its x), y to the back, z up from the top of the board.
"""
import os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import design as D
import models

TURN = {0: lambda x, y: (x, y), 90: lambda x, y: (y, -x), 180: lambda x, y: (-x, -y), 270: lambda x, y: (-y, x)}
out = ["// Made by board.py from ../design.py and ../models.py. Do not edit.",
       f"board_w = {D.BOARD_W}; board_h = {D.BOARD_H}; corner_front = {D.CORNER_FRONT}; corner_back = {D.CORNER_BACK};",
       f"holes = {[[D.BOARD_W - x, y] for x, y in D.HOLES]};",
       f"jacks_x = {[D.BOARD_W - D.PARTS[r]['at'][0] for r in ('J6', 'J7')]}; jack_z = {D.JACK_AXIS};",
       f"optical_x = {D.BOARD_W - D.OPTICAL_X}; optical_z = {models.OPTICAL_AXIS};",
       f"usb_x = {D.BOARD_W - D.PARTS['U1']['at'][0] - D.S3_ROW / 2}; usb_z = {models.T + 1.6};",
       f"light = {[round(D.BOARD_W - D.PARTS['U5']['at'][0] - D.LIGHT_SENSOR[0], 2), round(D.PARTS['U5']['at'][1] + D.LIGHT_SENSOR[1], 2)]}; light_z = {models.T + 1};",
       f"led_x = {round(D.BOARD_W - D.PARTS['D2']['at'][0] + 1.27, 2)}; led_z = {models.WHITE_AXIS}; led_tip = {round(D.PARTS['D2']['at'][1] - models._tip, 2)};",
       "module parts() {"]
for ref, part in D.PARTS.items():
    shape = models.shape_of(part)
    if not shape:
        continue
    px, py, rot = part["at"]
    out.append(f"  // {ref} {part['value']}")
    for kind, c, x1, y1, z1, x2, y2, z2 in models.SHAPES[shape]:
        (ax, ay), (bx, by) = TURN[rot](x1, y1), TURN[rot](x2, y2)
        x = sorted((D.BOARD_W - px - ax, D.BOARD_W - px - bx)); y = sorted((py + ay, py + by))
        size = [round(x[1] - x[0], 3), round(y[1] - y[0], 3), round(z2 - z1, 3)]
        solid = f"cube({size});"
        if kind == "cyly":
            solid = f"translate([{size[0] / 2:.3f}, 0, {size[2] / 2:.3f}]) rotate([-90, 0, 0]) cylinder(d = {size[0]}, h = {size[1]}, $fn = 32);"
        elif kind == "cylz":
            solid = f"translate([{size[0] / 2:.3f}, {size[1] / 2:.3f}, 0]) cylinder(d = {size[0]}, h = {size[2]}, $fn = 32);"
        out.append(f"  color({list(c)}) translate([{x[0]:.3f}, {y[0]:.3f}, {z1:.3f}]) {solid}")
out.append("}")
# Soldered pins on the underside: keep the base's posts away from them
pads = []
for ref, part in D.PARTS.items():
    px, py, rot = part["at"]
    name = part["fp"].split(":")[1]
    if name in D.MODULES:
        local = [p[2:4] for p in D.MODULES[name]["pads"]]
    elif name == "PJ-324M":
        local = [p[2:4] for p in D.JACK_PADS]
    elif name.startswith("JST"):
        local = [(2 * i, 0) for i in range(len(part["names"]))]
    else:
        local = {"R": [(0, 0), (7.62, 0)], "LED": [(0, 0), (2.54, 0)]}.get(part["kind"], [(0, 0)])
    for x, y in local:
        tx, ty = TURN[rot](x, y)
        pads.append([round(D.BOARD_W - px - tx, 2), round(py + ty, 2)])
out.append(f"pins = {pads};")
open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "parts.scad"), "w").write("\n".join(out) + "\n")
