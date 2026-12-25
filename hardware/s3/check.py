#!/usr/bin/env python3
"""Layout rules that KiCad's own check does not know: noise, antennas, solderability. Fails on a violation."""
import math
import sys
from collections import Counter, defaultdict
import pcbnew
import design as D

b = pcbnew.LoadBoard("aria-s3.kicad_pcb")
xy = lambda p: (p.x / 1e6, p.y / 1e6)
tracks = [t for t in b.GetTracks() if t.GetClass() != "PCB_VIA"]
vias = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]
name = lambda t: t.GetNetname().lstrip("/")
bad = []

# 1. Short connections where length matters (mm of track in total)
length = defaultdict(float)
for t in tracks:
    length[name(t)] += t.GetLength() / 1e6
for net, limit in dict(VNEG=5, CAPP=5, CAPM=6, LDOO=5, VREF=9, SW=6, FB=8, ADC_DOUT=6, DAC_L=12, DAC_R=12, USB_DP=10, USB_DM=10).items():
    if length[net] > limit:
        bad.append(f"{net} is {length[net]:.1f} mm long, at most {limit}")

# 2. Quiet lines must not run beside fast ones (less than 0.6 mm apart on the same layer)
QUIET = {f"TOUCH{i}{s}" for i in range(1, D.TOUCHES + 1) for s in ("", "_S3")} | {f"{n}_{s}" for n in ("IN", "DIV", "VIN", "OUT", "DAC") for s in "LR"} | {"VREF"}
FAST = {"BCK", "LRCK", "DAC_DIN", "MCLK", "ADC_OUT", "ADC_DOUT", "BCK_S3", "LRCK_S3", "DIN_S3", "MCLK_S3", "BT_BCK", "BT_WS", "BT_RX_DATA", "BT_TX_DATA",
        "USB_P", "USB_N", "USB_DP", "USB_DM", "SW", "CAPP", "CAPM", "VNEG", "MIC_CLK", "MIC_CLK_BT", "MIC_DATA", "LIGHT_IN_A", "LIGHT_OUT_A", "POWER_LIGHT_A"}
def distance(p, s, e):
    dx, dy = e[0] - s[0], e[1] - s[1]
    u = max(0, min(1, ((p[0] - s[0]) * dx + (p[1] - s[1]) * dy) / ((dx * dx + dy * dy) or 1)))
    return math.hypot(p[0] - s[0] - u * dx, p[1] - s[1] - u * dy)
SWITCHING = FAST | {"SDA", "SCL", "S3_TX", "S3_RX", "BT_UART_TX", "BT_UART_RX", "LIGHT_IN", "LIGHT_OUT", "POWER_LIGHT", "KNOB_A", "KNOB_B", "KNOB_PUSH", "INDICATOR1", "INDICATOR2", "INDICATOR3", "INDICATOR4", "INDICATOR5", "INDICATOR6"}
TOUCH = {n for n in QUIET if n.startswith("TOUCH")}
def disturbs(f, q):                                # a touch line also must not run beside another one, or a tap is felt twice
    return name(f) in SWITCHING or name(f) in TOUCH and name(f)[:6] != name(q)[:6] if name(q) in TOUCH else name(f) in FAST
beside = Counter()
for q in tracks:
    if name(q) not in QUIET: continue
    a, e, n = xy(q.GetStart()), xy(q.GetEnd()), max(1, int(q.GetLength() / 2e5))
    for f in tracks:
        if disturbs(f, q) and f.GetLayer() == q.GetLayer():
            for i in range(n):
                u = (i + 0.5) / n
                if distance((a[0] + u * (e[0] - a[0]), a[1] + u * (e[1] - a[1])), xy(f.GetStart()), xy(f.GetEnd())) - (q.GetWidth() + f.GetWidth()) / 2e6 < 0.6:
                    beside[name(q), name(f)] += q.GetLength() / 1e6 / n
for (q, f), mm in beside.most_common():
    print(f"  {q} beside {f}: {mm:.1f} mm")
    if mm > 5:
        bad.append(f"{q} runs beside {f} for {mm:.1f} mm")

# 2b. Analog audio belongs on the top, next to the ground plane; the bottom is next to the 3.3 V layer with its digital noise
below = Counter()
for t in tracks:
    if t.GetLayer() == pcbnew.B_Cu and name(t) in QUIET and not name(t).startswith("TOUCH"):
        below[name(t)] += t.GetLength() / 1e6
for q, mm in below.most_common():
    print(f"  {q} on the bottom: {mm:.1f} mm")
    if mm > (0 if q[:3] in ("VRE", "DAC", "VIN") else 25):
        bad.append(f"{q} runs on the bottom for {mm:.1f} mm")

# 3. No vias in soldering pads (they suck the solder away); the ground pads under the two modules have them on purpose
for v in vias:
    for f in b.GetFootprints():
        for p in f.Pads():
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD and p.GetBoundingBox().Contains(v.GetPosition()) and f.GetReference() not in ("U1", "U2") and not f.GetReference().startswith("TP"):
                bad.append(f"via in pad {f.GetReference()}.{p.GetNumber()}")

# 4. The antennas (the outer 6 mm of each module) are over the cut-outs, not over the board
for ref, (x1, y1, x2, y2) in zip(("U1", "U2"), D.NOTCHES):
    fab = [g.GetBoundingBox() for g in b.FindFootprintByReference(ref).GraphicalItems() if g.GetLayer() == pcbnew.F_Fab and g.GetClass() == "PCB_SHAPE"]
    left, right = min(bb.GetLeft() for bb in fab) / 1e6, max(bb.GetRight() for bb in fab) / 1e6
    over = x2 - left if ref == "U1" else right - x1
    print(f"  {ref}: {over:.1f} mm of the module over its cut-out")
    if over < 5.9:
        bad.append(f"{ref}: antenna over the board")

# 5. Ground plane whole: only pads, vias and the springs' openings in it
if any(t.GetLayer() == pcbnew.In1_Cu for t in tracks):
    bad.append("tracks in the ground plane")

# 6. No fast or analog line below a touch spring
for z in b.Zones():
    if z.GetIsRuleArea() and not z.GetDoNotAllowTracks():
        c = xy(z.GetBoundingBox().GetCenter())
        for net, layer in {(name(t), t.GetLayerName()) for t in tracks if name(t) in FAST | QUIET and not name(t).startswith("TOUCH") and distance(c, xy(t.GetStart()), xy(t.GetEnd())) < 3}:
            bad.append(f"{net} on {layer} below the spring at {c}")

print("\n".join("BAD: " + x for x in bad) or "layout rules: ok")
sys.exit(bool(bad))
