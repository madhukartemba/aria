#!/usr/bin/env python3
"""route.py export: board -> Specctra file for the autorouter. route.py import: result -> board, plus ground planes."""
import sys
import pcbnew
import design as D

N = "aria-carrier"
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
                v.SetWidth(pcbnew.FromMM(0.7)); v.SetDrill(pcbnew.FromMM(0.35))
                b.Add(v); n += 1
            x += 4.0
        y += 4.0
    filler.Fill(b.Zones())
    print(n, "ground vias")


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
else:
    assert pcbnew.ImportSpecctraSES(b, f"out/{N}.ses")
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
