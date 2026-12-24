#!/usr/bin/env python3
"""Layout rules that KiCad's own check does not know: noise, antennas, solderability. Fails on a violation."""
import math
import sys
from collections import Counter, defaultdict
import pcbnew
import design as D

b = pcbnew.LoadBoard("aria-s31.kicad_pcb")
xy = lambda p: (p.x / 1e6, p.y / 1e6)
tracks = [t for t in b.GetTracks() if t.GetClass() != "PCB_VIA"]
vias = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]
name = lambda t: t.GetNetname().lstrip("/")
bad = []

# 1. Short connections where length matters (mm of track in total)
length = defaultdict(float)
for t in tracks:
    length[name(t)] += t.GetLength() / 1e6
for net, limit in dict(VNEG=5, CAPP=5, CAPM=6, LDOO=5, VREF=9, SW=6, FB=8, ADC_DOUT=6, DAC_L=12, DAC_R=12).items():
    if length[net] > limit:
        bad.append(f"{net} is {length[net]:.1f} mm long, at most {limit}")

# 2. Quiet lines must not run beside fast ones (less than 0.6 mm apart on the same layer)
QUIET = {f"TOUCH{i}{s}" for i in range(1, D.TOUCHES + 1) for s in ("", "_MCU")} | {f"{n}_{s}" for n in ("IN", "DIV", "VIN", "OUT", "DAC") for s in "LR"} | {"VREF"}
FAST = {"BCK", "LRCK", "DAC_DIN", "MCLK", "ADC_OUT", "ADC_DOUT", "BCK_MCU", "LRCK_MCU", "DIN_MCU", "MCLK_MCU",
        "USB_P", "USB_N", "USB_DP", "USB_DM", "SW", "CAPP", "CAPM", "VNEG", "MIC_CLK", "MIC_CLK_MCU", "MIC_DATA", "IN_LIGHT", "OUT_LIGHT", *(f"{n}_LIGHT_{c}K" for n in ("IN", "OUT") for c in "RGB")} | {f"LIGHT4_{c}{k}" for c in "RGB" for k in ("", "K")}
def distance(p, s, e):
    dx, dy = e[0] - s[0], e[1] - s[1]
    u = max(0, min(1, ((p[0] - s[0]) * dx + (p[1] - s[1]) * dy) / ((dx * dx + dy * dy) or 1)))
    return math.hypot(p[0] - s[0] - u * dx, p[1] - s[1] - u * dy)
SWITCHING = FAST | {"SDA", "SCL", "TX", "RX", "JTAG_N", "JTAG_P", "KNOB_A", "KNOB_B", "KNOB_PUSH", "IN_LIGHT", "OUT_LIGHT"} | {f"LIGHT{n}_{c}{k}" for n in (1, 2, 3) for c in "RGB" for k in ("", "K")}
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

# 3. No vias in soldering pads (they suck the solder away); the ground pad under the module has them on purpose
for v in vias:
    for f in b.GetFootprints():
        for p in f.Pads():
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD and p.GetBoundingBox().Contains(v.GetPosition()) and f.GetReference() not in ("U1",) and not f.GetReference().startswith("TP"):
                bad.append(f"via in pad {f.GetReference()}.{p.GetNumber()}")

# 4. The antenna (the outer 6 mm of the module) is over the cut-out, not over the board
for ref, (x1, y1, x2, y2) in zip(("U1",), D.NOTCHES):
    fab = [g.GetBoundingBox() for g in b.FindFootprintByReference(ref).GraphicalItems() if g.GetLayer() == pcbnew.F_Fab and g.GetClass() == "PCB_SHAPE"]
    over = x2 - min(bb.GetLeft() for bb in fab) / 1e6
    print(f"  {ref}: {over:.1f} mm of the module over its cut-out")
    if over < 5.9:
        bad.append(f"{ref}: antenna over the board")

# 5. Ground and 3.3 V planes whole: only pads, vias and the springs' openings in it
for layer, what in ((pcbnew.In1_Cu, "ground"), (pcbnew.In2_Cu, "3.3 V")):
    if any(t.GetLayer() == layer for t in tracks): bad.append(f"tracks in the {what} plane")

# 6. No fast or analog line below a touch spring
for z in b.Zones():
    if z.GetIsRuleArea() and not z.GetDoNotAllowTracks():
        c = xy(z.GetBoundingBox().GetCenter())
        for net, layer in {(name(t), t.GetLayerName()) for t in tracks if name(t) in FAST | QUIET and not name(t).startswith("TOUCH") and distance(c, xy(t.GetStart()), xy(t.GetEnd())) < 3}:
            bad.append(f"{net} on {layer} below the spring at {c}")

# 7. USB at 480 Mbit/s: two lines of the same length and width, few changes of layer, each with a ground via beside it
pads = {(f.GetReference(), p.GetNumber()): p for f in b.GetFootprints() for p in f.Pads()}
def way(net, *ends):
    """Shortest way along a net's tracks from pad to pad (mm)."""
    places = defaultdict(set)                      # tracks meet where they end at the same spot, in the same via or in the same pad
    spots = [(p.GetBoundingBox(), k) for k, p in pads.items() if p.GetNetname() == "/" + net]
    def node(p):
        return next((k for box, k in spots if box.Contains(p)), (round(p.x / 1e4), round(p.y / 1e4)))
    for t in tracks:
        if name(t) == net:
            a, e = node(t.GetStart()), node(t.GetEnd())
            places[a].add((e, t.GetLength() / 1e6)); places[e].add((a, t.GetLength() / 1e6))
    best, todo = {ends[0]: 0.0}, [ends[0]]
    while todo:
        n = min(todo, key=best.get); todo.remove(n)
        for m, d in places[n]:
            if best[n] + d < best.get(m, 1e9) - 1e-9: best[m] = best[n] + d; todo.append(m)
    return best.get(ends[1], math.inf)
usb = {}
for side, plug, chip, r, pin in (("N", "B7", "3", "R5", "54"), ("P", "B6", "4", "R6", "55")):
    d = "USB_DM" if side == "N" else "USB_DP"
    usb[side] = way(f"USB_{side}", ("J1", plug), ("U6", chip)) + way(f"USB_{side}", ("U6", chip), (r, "1")) + way(d, (r, "2"), ("U1", pin))
    if length[d] > way(d, (r, "2"), ("U1", pin)) + 0.1: bad.append(f"{d} has a branch")
    if any(name(t) == d and abs(t.GetWidth() / 1e6 - D.PAIR_WIDTH) > 0.001 for t in tracks): bad.append(f"{d} is not {D.PAIR_WIDTH} mm wide everywhere")
    own = [xy(v.GetPosition()) for v in vias if name(v) == d]
    if len(own) != 2: bad.append(f"{d} has {len(own)} vias instead of 2")
    for v in own:
        if not any(name(g) == "GND" and math.dist(v, xy(g.GetPosition())) < 2.3 for g in vias): bad.append(f"{d}: no ground via beside the one at {v}")
print(f"  USB: D- {usb['N']:.1f} mm, D+ {usb['P']:.1f} mm")
if max(usb.values()) > 40 or abs(usb["N"] - usb["P"]) > 1.0: bad.append("USB lines too long or not equally long")

# 8. Under the module: heat vias in the gaps between its ground pads, none in a pad or right beside the hidden ones, where they would suck the solder away
ground = [pads_ for f in b.GetFootprints() if f.GetReference() == "U1" for pads_ in f.Pads() if pads_.GetNumber() == "41"]
box = [min(p.GetBoundingBox().GetLeft() for p in ground), min(p.GetBoundingBox().GetTop() for p in ground), max(p.GetBoundingBox().GetRight() for p in ground), max(p.GetBoundingBox().GetBottom() for p in ground)]
heat = [v for v in vias if name(v) == "GND" and box[0] <= v.GetPosition().x <= box[2] and box[1] <= v.GetPosition().y <= box[3]]
print(f"  {len(heat)} heat vias under the module")
if len(heat) < 9: bad.append(f"only {len(heat)} heat vias under the module, Espressif asks for 9")
for v in vias:
    x, y = v.GetPosition().x, v.GetPosition().y
    for p in ground:
        if p.GetBoundingBox().Contains(v.GetPosition()): bad.append(f"heat via in a ground pad at {xy(v.GetPosition())}")
    for n in range(42, 62):
        q = pads["U1", str(n)].GetBoundingBox()
        if math.hypot(max(q.GetLeft() - x, 0, x - q.GetRight()), max(q.GetTop() - y, 0, y - q.GetBottom())) / 1e6 < 0.5:       # to the middle of the via
            bad.append(f"via right beside U1.{n}")

print("\n".join("BAD: " + x for x in bad) or "layout rules: ok")
sys.exit(bool(bad))
