#!/usr/bin/env python3
"""route.py export: board -> file for the autorouter. route.py import: result -> board, ground vias, planes filled."""
import sys
import pcbnew
import design as D

N = "aria-v2"
mm = lambda x, y: pcbnew.VECTOR2I(pcbnew.FromMM(float(x)), pcbnew.FromMM(float(y)))
b = pcbnew.LoadBoard(N + ".kicad_pcb")


def stitch():
    """Ground vias wherever all three ground layers have copper around the spot, closer along the edges."""
    filler = pcbnew.ZONE_FILLER(b)
    filler.Fill(b.Zones())
    ground = [z for z in b.Zones() if not z.GetIsRuleArea() and z.GetNetname() == "/GND"]
    gnd, r, n = b.FindNet("/GND"), 0.45, 0
    done = []
    spots = [(1.2 + i * 2.0, 1.2 + j * 2.0) for j in range(int(D.H / 2)) for i in range(int(D.W / 2))]
    edge = lambda x, y: min(x, y, D.W - x, D.H - y) < 3
    for x, y in sorted(spots, key=lambda s: not edge(*s)):
        if any((x - u) ** 2 + (y - v) ** 2 < (2.5 if edge(x, y) else 4.5) ** 2 for u, v in done):
            continue
        around = [(x + dx * r, y + dy * r) for dx in (-1, 0, 1) for dy in (-1, 0, 1)]
        if all(z.HitTestFilledArea(z.GetFirstLayer(), mm(*q), 0) for z in ground for q in around):
            v = pcbnew.PCB_VIA(b)
            v.SetPosition(mm(x, y)); v.SetNet(gnd); v.SetWidth(pcbnew.FromMM(0.6)); v.SetDrill(pcbnew.FromMM(0.3))
            b.Add(v); done.append((x, y)); n += 1
    filler.Fill(b.Zones())
    print(n, "ground vias")


if sys.argv[1] == "export":
    for d in list(b.GetDrawings()):                 # a slightly smaller outline keeps tracks off the edge
        if d.GetLayer() == pcbnew.Edge_Cuts:
            b.Delete(d)
    m, k = 0.25, 0.25 + 0.59 * D.CORNER
    pts = [(k, m), (D.W - k, m), (D.W - m, k), (D.W - m, D.H - k), (D.W - k, D.H - m), (k, D.H - m), (m, D.H - k), (m, k)]
    for p, q in zip(pts, pts[1:] + pts[:1]):
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT); s.SetStart(mm(*p)); s.SetEnd(mm(*q)); s.SetLayer(pcbnew.Edge_Cuts); b.Add(s)
    for z in list(b.Zones()):                       # the router needs the two inner planes only
        if not z.GetIsRuleArea() and z.GetFirstLayer() in (pcbnew.F_Cu, pcbnew.B_Cu):
            b.Delete(z)
    assert pcbnew.ExportSpecctraDSN(b, f"out/{N}.dsn")
else:
    assert pcbnew.ImportSpecctraSES(b, f"out/{N}.ses")
    stitch()
    pcbnew.SaveBoard(N + ".kicad_pcb", b)
    import generate
    generate.write_project()
