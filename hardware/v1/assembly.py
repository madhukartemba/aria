#!/usr/bin/env python3
"""Drawing for soldering by hand, two A4 pages: part numbers, then values. Writes out/assembly-1.svg and -2.svg."""
from html import escape
import pcbnew
import design as D

SCALE = 2.5
b = pcbnew.LoadBoard("aria-v1.kicad_pcb")
LEFT, TOP = 105 - D.W / 2 * SCALE, 40

(_, T1, LX, B1), (RX, _, _, _) = D.NOTCHES
K, W, H = D.CORNER, D.W, D.H
OUTLINE = (f"M{K} 0H{W - K}A{K} {K} 0 0 1 {W} {K}V{T1}H{RX}V{B1}H{W}V{H - K}A{K} {K} 0 0 1 {W - K} {H}"
           f"H{K}A{K} {K} 0 0 1 0 {H - K}V{B1}H{LX}V{T1}H0V{K}A{K} {K} 0 0 1 {K} 0Z")


def page(number, title, label):
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" width="210mm" height="297mm" viewBox="0 0 210 297" font-family="DejaVu Sans, sans-serif">',
         '<rect width="210" height="297" fill="#fff"/>',
         f'<text x="12" y="16" font-size="6" font-weight="bold">Aria {D.VERSION}: {title}</text>',
         f'<text x="12" y="23" font-size="3.4">Seen from the top, {SCALE} times life size. The red dot marks pin 1; on D1 and D21 to D30 it is the cathode.</text>',
         f'<g transform="translate({LEFT} {TOP}) scale({SCALE})">',
         f'<path d="{OUTLINE}" fill="#f7f7f4" stroke="#000" stroke-width=".15"/>']
    o += [f'<circle cx="{x}" cy="{y}" r="1.6" fill="#fff" stroke="#000" stroke-width=".1"/>' for x, y in D.HOLES]
    o += [f'<rect x="{x}" y="17.3" width="25.6" height="18.1" fill="#ecebe4" stroke="#555" stroke-width=".08"/>' for x in (0.4, W - 26.05)]
    texts, dots = [], []
    for f in sorted(b.GetFootprints(), key=lambda f: f.GetReference()):
        ref = f.GetReference()
        if ref not in D.PARTS or D.PARTS[ref]["kind"] == "TP":
            continue
        for g in f.GraphicalItems():
            if g.GetLayer() == pcbnew.F_Fab and g.GetClass() == "PCB_SHAPE" and ref not in ("U1", "U2") and g.GetShape() == pcbnew.SHAPE_T_SEGMENT:
                s, e = g.GetStart(), g.GetEnd()
                o.append(f'<path d="M{s.x / 1e6} {s.y / 1e6}L{e.x / 1e6} {e.y / 1e6}" stroke="#555" stroke-width=".08"/>')
        for p in f.Pads():
            poly = pcbnew.SHAPE_POLY_SET()
            p.TransformShapeToPolygon(poly, pcbnew.F_Cu, 0, 10000, pcbnew.ERROR_INSIDE)
            for i in range(poly.OutlineCount()):
                c = poly.Outline(i)
                pts = " ".join(f"{c.CPoint(j).x / 1e6:.3f},{c.CPoint(j).y / 1e6:.3f}" for j in range(c.PointCount()))
                o.append(f'<polygon points="{pts}" fill="#cfd8e3" stroke="#8795a6" stroke-width=".05"/>')
        if D.PARTS[ref]["kind"] in ("IC", "LED", "D") and not ref.startswith("J"):
            q = [p for p in f.Pads() if p.GetNumber() == "1"][0].GetPosition()
            dots.append(f'<circle cx="{q.x / 1e6}" cy="{q.y / 1e6}" r=".25" fill="#d00" stroke="#fff" stroke-width=".08"/>')
        t = label(ref, D.PARTS[ref])
        box = f.GetCourtyard(pcbnew.F_CrtYd).BBox()
        if ref == "DS1":                               # the module, above the small parts
            o.append(f'<rect x="{f.GetPosition().x / 1e6 - 18.81}" y="{f.GetPosition().y / 1e6 - 5.2}" width="38" height="12" fill="none" stroke="#0b4fd0" stroke-width=".12" stroke-dasharray=".8 .5"/>')
        if not box.GetWidth():
            box = f.GetBoundingBox(False)
        w, h = box.GetWidth() / 1e6, box.GetHeight() / 1e6
        c = box.GetCenter() if ref not in ("U1", "U2", "DS1") else f.GetPosition()
        up = h > w * 1.3
        size = min(1.6, 0.8 * min(w, h), 1.25 * max(w, h) / max(len(t), 2))
        turn = f' transform="rotate(-90 {c.x / 1e6} {c.y / 1e6})"' if up else ""
        color = "#0b4fd0" if ref in D.FACTORY_SKIP else "#000"
        texts.append(f'<text x="{c.x / 1e6}" y="{c.y / 1e6}" font-size="{size:.2f}" font-weight="bold" fill="{color}" text-anchor="middle" dominant-baseline="central"'
                     f' paint-order="stroke" stroke="#fff" stroke-width="{size * 0.18:.2f}"{turn}>{escape(t)}</text>')
    o += texts + dots + ["</g>"]
    o.append(f'<text x="105" y="{TOP + D.H * SCALE + 14}" font-size="3.4" text-anchor="middle">Back edge: USB-C, RESET, BOOT, line-in, line-out. JLCPCB places everything except the parts in blue.</text></svg>')
    open(f"out/assembly-{number}.svg", "w").write("\n".join(o))


SHORT = {"ESP32-S3-WROOM-1-N16R8": "ESP32-S3", "ESP32-WROOM-32E-N4": "ESP32", "2 A polyfuse": "2 A", "120 ohm bead": "bead", "SRV05-4": "SRV05",
         "TLV62569DBV": "TLV62569", "SK6812SIDE-A": "RGB", "2.2 uH": "2.2 uH"}
page(1, "part numbers", lambda ref, p: ref)
page(2, "values", lambda ref, p: SHORT.get(p["value"], p["value"]))
