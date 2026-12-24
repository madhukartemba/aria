#!/usr/bin/env python3
"""Parts list from design.py: out/bom.csv (columns as JLCPCB and LCSC want them)."""
import csv
import design as D

groups = {}
for ref, p in D.PARTS.items():
    if p["kind"] == "TP":
        continue
    if p["kind"] == "TOUCH":
        p["value"] = "Touch spring"

    groups.setdefault((p["value"], p["fp"].split(":")[1], p["lcsc"]), []).append(ref)
with open("out/bom.csv", "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["Comment", "Designator", "Footprint", "LCSC", "Quantity"])
    for (value, fp, lcsc), refs in groups.items():
        w.writerow([value, ",".join(refs), fp, lcsc, len(refs)])
print(f"{len(D.PARTS)} parts, {len(groups)} different")
