#!/usr/bin/env python3
"""Files for JLCPCB's Economic assembly: out/jlcpcb/bom.csv and cpl.csv (positions). The rest is soldered by hand."""
import csv
import math
import os
import pcbnew
import design as D

b = pcbnew.LoadBoard("aria-s31.kicad_pcb")
os.makedirs("out/jlcpcb", exist_ok=True)
groups, rows = {}, []
for ref, p in D.PARTS.items():
    if ref in D.FACTORY_SKIP:
        continue
    value, lcsc = D.FACTORY_PART.get(ref, (p["value"], p["lcsc"]))
    f = b.FindFootprintByReference(ref)
    name = p["fp"].split(":")[1]
    assert lcsc, ref
    assert name == str(f.GetFPID().GetLibItemName()), ref
    groups.setdefault((value, name, lcsc), []).append(ref)
    turn = next((t for start, t in D.FACTORY_TURN.items() if name.startswith(start)), 0)
    dx, dy = next((s for start, s in D.FACTORY_SHIFT.items() if name.startswith(start)), (0, 0))
    at, a = f.GetPosition(), math.radians(f.GetOrientationDegrees())
    x, y = at.x / 1e6 + dx * math.cos(a) + dy * math.sin(a), at.y / 1e6 - dx * math.sin(a) + dy * math.cos(a)
    rows.append([ref, f"{x:.3f}mm", f"{-y:.3f}mm", "Top", int(f.GetOrientationDegrees() + turn) % 360])
with open("out/jlcpcb/bom.csv", "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["Comment", "Designator", "Footprint", "JLCPCB Part #"])
    w.writerows([v, ",".join(refs), fp, lcsc] for (v, fp, lcsc), refs in groups.items())
with open("out/jlcpcb/cpl.csv", "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
    w.writerows(rows)
print(f"JLCPCB's files: {len(rows)} parts of {len(groups)} types; untick {', '.join(sorted(D.FACTORY_UNTICK))} to solder them by hand")
