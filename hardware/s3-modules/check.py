#!/usr/bin/env python3
"""Layout rules that KiCad's own check does not know. Prints what it measured, fails on a violation."""
import math
import sys
from collections import Counter, defaultdict
import pcbnew
import design as D

b = pcbnew.LoadBoard("aria-modules.kicad_pcb")
xy = lambda p: (p.x / 1e6, p.y / 1e6)
tracks = [t for t in b.GetTracks() if t.GetClass() != "PCB_VIA"]
vias = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]
name = lambda t: t.GetNetname().lstrip("/")
bad = []


def distance(p, s, e):
    dx, dy = e[0] - s[0], e[1] - s[1]
    u = max(0, min(1, ((p[0] - s[0]) * dx + (p[1] - s[1]) * dy) / ((dx * dx + dy * dy) or 1)))
    return math.hypot(p[0] - s[0] - u * dx, p[1] - s[1] - u * dy)


if b.GetCopperLayerCount() != 2:
    bad.append("the board must have two copper layers")

# 1. Audio lines: short, and not beside digital ones (less than 1 mm apart on the same side)
QUIET = set(D.AUDIO)
STEADY = QUIET | {"GND", "+5V", "+3V3", "XSMT", "BT_EN", "BT_IO0", "LIGHT_A", "LIGHT_ON", "BT_BOOT_TX", "BT_BOOT_RX"}
# STEADY: still while music plays; the two BOOT lines only move when the ESP32 starts or is programmed
length = defaultdict(float)
for t in tracks:
    length[name(t)] += t.GetLength() / 1e6
for net in sorted(QUIET):
    print(f"  {net}: {length[net]:.0f} mm")
    if length[net] > 60:
        bad.append(f"{net} is {length[net]:.0f} mm long")
beside = Counter()
for q in tracks:
    if name(q) not in QUIET:
        continue
    a, e, n = xy(q.GetStart()), xy(q.GetEnd()), max(1, int(q.GetLength() / 2e5))
    for f in tracks:
        if name(f) in STEADY or f.GetLayer() != q.GetLayer():
            continue
        for i in range(n):
            u = (i + 0.5) / n
            p = (a[0] + u * (e[0] - a[0]), a[1] + u * (e[1] - a[1]))
            if distance(p, xy(f.GetStart()), xy(f.GetEnd())) - (q.GetWidth() + f.GetWidth()) / 2e6 < 1.0:
                beside[name(q), name(f)] += q.GetLength() / 1e6 / n
for (q, f), mm in beside.most_common():
    print(f"  {q} beside {f}: {mm:.1f} mm")
    if mm > 6:
        bad.append(f"{q} runs beside {f} for {mm:.1f} mm")

# 2. No via in or against a soldering pad: it would drink the solder
for v in vias:
    p, r = xy(v.GetPosition()), v.GetWidth(pcbnew.F_Cu) / 2e6
    for f in b.GetFootprints():
        for pad in f.Pads():
            if pad.GetEffectiveShape(pcbnew.F_Cu).Collide(v.GetPosition(), int(r * 1e6)):
                bad.append(f"via at {p[0]:.1f}, {p[1]:.1f} touches {f.GetReference()}.{pad.GetNumber()}")

# 3. Power tracks at their full width everywhere
for t in tracks:
    want = D.POWER_NETS.get(name(t))
    if want and t.GetWidth() / 1e6 < want - 0.01:
        bad.append(f"{name(t)} only {t.GetWidth() / 1e6:.2f} mm wide at {xy(t.GetStart())}")

# 4. One ground: how much of each side it covers
b.BuildConnectivity()
for z in b.Zones():
    if not z.GetIsRuleArea():
        z.CalculateFilledArea()
        share = z.GetFilledArea() / 1e12 / (D.BOARD_W * D.BOARD_H)
        print(f"  ground on {b.GetLayerName(z.GetLayer())}: {share * 100:.0f} % of the board, {z.GetFilledPolysList(z.GetLayer()).OutlineCount()} pieces")
print(f"  {len(vias)} vias, {sum(length.values()) / 1000:.2f} m of track")

for x in bad:
    print("BAD:", x)
sys.exit(bool(bad))
