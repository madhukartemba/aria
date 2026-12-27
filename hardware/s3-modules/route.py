#!/usr/bin/env python3
"""route.py export [order]: board -> Specctra file for the autorouter. route.py import: result -> board, plus ground planes."""
import random
import re
import sys
import pcbnew
import design as D

N = "aria-modules"
mm = lambda x, y: pcbnew.VECTOR2I(pcbnew.FromMM(float(x)), pcbnew.FromMM(float(y)))


def stitch(b):
    """Join the ground of both sides with vias wherever both have some."""
    filler = pcbnew.ZONE_FILLER(b)
    filler.Fill(b.Zones())
    zones = {z.GetLayer(): z for z in b.Zones() if not z.GetIsRuleArea()}
    gnd, r, n = b.FindNet("/GND"), 0.6, 0
    y = 2.0
    while y < D.BOARD_H - 1:
        x = 2.0
        while x < D.BOARD_W - 1:
            around = [(x + dx * r, y + dy * r) for dx in (-1, 0, 1) for dy in (-1, 0, 1)]
            if all(z.HitTestFilledArea(layer, mm(*q), 0) for layer, z in zones.items() for q in around):
                v = pcbnew.PCB_VIA(b)
                v.SetPosition(mm(x, y)); v.SetNet(gnd)
                v.SetWidth(pcbnew.FromMM(0.8)); v.SetDrill(pcbnew.FromMM(0.3))
                b.Add(v); n += 1
            x += 4.0
        y += 4.0
    filler.Fill(b.Zones())
    print(n, "ground vias")


def shuffle_nets(file, order):
    """The router finds another way for every order of the nets, some better than others. 0 is KiCad's own, which changes whenever the board is drawn again."""
    text = open(file).read()

    def end(i):                                     # of the bracket that opens at i
        depth = 0
        while True:
            depth += (text[i] == "(") - (text[i] == ")"); i += 1
            if not depth: return i
    first = i = text.index("(net ", text.index("(network")); nets = []
    while text.startswith("(net ", i):
        nets.append(text[i:end(i)]); i = end(i)
        while text[i].isspace(): i += 1
    if order: random.Random(order).shuffle(nets)
    open(file, "w").write(text[:first] + "\n    ".join(nets) + "\n    " + text[i:])


def audio_apart(file):
    """For the router only: other tracks stay 0.55 mm away from the audio lines (and the next pin still fits)."""
    text = open(file).read()
    for n in D.AUDIO:
        text = re.sub(r"(\(class kicad_default[^()]*?)\s/" + n + r"(?=\s)", r"\1", text, count=1)
    i = text.index("(class ")
    names = " ".join("/" + n for n in D.AUDIO)
    open(file, "w").write(text[:i] + f'(class audio {names}\n      (circuit (use_via "Via[0-1]_800:300_um"))\n      (rule (width 300) (clearance 550))\n    )\n    ' + text[i:])


b = pcbnew.LoadBoard(N + ".kicad_pcb")
if sys.argv[1] == "export":
    # The router only knows the outline: show it a smaller one, to keep tracks off the edge.
    for d in list(b.GetDrawings()):
        if d.GetLayer() == pcbnew.Edge_Cuts:
            b.Delete(d)
    m, w, h = 0.35, D.BOARD_W, D.BOARD_H
    f, k = (m + 0.59 * r for r in (D.CORNER_FRONT, D.CORNER_BACK))   # straight cuts inside the round corners
    pts = [(f, m), (w - f, m), (w - m, f), (w - m, h - k), (w - k, h - m), (k, h - m), (m, h - k), (m, f)]
    for p, q in zip(pts, pts[1:] + pts[:1]):
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT)
        s.SetStart(mm(*p)); s.SetEnd(mm(*q)); s.SetLayer(pcbnew.Edge_Cuts)
        b.Add(s)
    assert pcbnew.ExportSpecctraDSN(b, f"out/{N}.dsn")
    shuffle_nets(f"out/{N}.dsn", int(sys.argv[2]) if len(sys.argv) > 2 else 0)
    audio_apart(f"out/{N}.dsn")
else:
    assert pcbnew.ImportSpecctraSES(b, f"out/{N}.ses")
    for t in b.GetTracks():                        # 0.25 mm of copper round every hole
        if t.GetClass() == "PCB_VIA":
            t.SetWidth(pcbnew.FromMM(0.8)); t.SetDrill(pcbnew.FromMM(0.3))
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):       # ground on both sides, except at the antennas
        z = pcbnew.ZONE(b)
        z.SetLayer(layer)
        z.SetNet(b.FindNet("/GND"))
        o = z.Outline(); o.NewOutline()
        m = 0.5
        for x, y in ((m, m), (D.BOARD_W - m, m), (D.BOARD_W - m, D.BOARD_H - m), (m, D.BOARD_H - m)):
            o.Append(mm(x, y))
        z.SetLocalClearance(pcbnew.FromMM(0.3))
        z.SetMinThickness(pcbnew.FromMM(0.25))
        z.SetThermalReliefGap(pcbnew.FromMM(0.35))
        z.SetThermalReliefSpokeWidth(pcbnew.FromMM(0.5))
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        b.Add(z)
    stitch(b)
    pcbnew.SaveBoard(N + ".kicad_pcb", b)
    import generate
    generate.write_project()
