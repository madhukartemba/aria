#!/usr/bin/env python3
"""route.py export [order]: board -> file for the autorouter. route.py import: result -> board, ground vias, planes filled."""
import random
import re
import sys
import pcbnew
import design as D

N = "aria-s31"
mm = lambda x, y: pcbnew.VECTOR2I(pcbnew.FromMM(float(x)), pcbnew.FromMM(float(y)))
b = pcbnew.LoadBoard(N + ".kicad_pcb")


def pump_ground():
    """Where straighten_charge_pump() puts its via."""
    pin = [p.GetPosition() for p in b.FindFootprintByReference("U4").Pads() if p.GetNumber() == "3"][0]
    return pcbnew.VECTOR2I(pin.x, pin.y - 1400000)


def microphone_ground():
    """Where ground_microphone() puts its via."""
    ring = [p.GetPosition() for p in b.FindFootprintByReference("U9").Pads() if p.GetNumber() == "3"][0]
    return pcbnew.VECTOR2I(ring.x, ring.y + pcbnew.FromMM(0.95))


def reserve(spot, *layers):
    """Keep the router away from a via that is only added after it."""
    z = pcbnew.ZONE(b); z.SetIsRuleArea(True); z.SetDoNotAllowTracks(True); z.SetDoNotAllowVias(True); z.SetDoNotAllowPads(False); z.SetDoNotAllowFootprints(False)
    s = pcbnew.LSET()
    for l in layers: s.AddLayer(l)
    z.SetLayerSet(s)
    r, k, o = 480000, 200000, z.Outline(); o.NewOutline()
    for x, y in ((-k, -r), (k, -r), (r, -k), (r, k), (k, r), (-k, r), (-r, k), (-r, -k)): o.Append(spot.x + x, spot.y + y)
    b.Add(z)


def no_vias_beside_hidden_pads():
    """The small pads under the module can only be soldered from below: no via within 0.5 mm of them."""
    pads = {int(p.GetNumber()): p.GetBoundingBox() for p in b.FindFootprintByReference("U1").Pads() if int(p.GetNumber()) >= 42}
    for row in (range(42, 50), range(50, 56), range(56, 62)):
        m = pcbnew.FromMM(0.22)                     # and the via's own 0.3
        x1, y1 = min(pads[n].GetLeft() for n in row) - m, min(pads[n].GetTop() for n in row) - m
        x2, y2 = max(pads[n].GetRight() for n in row) + m, max(pads[n].GetBottom() for n in row) + m
        z = pcbnew.ZONE(b); z.SetIsRuleArea(True); z.SetDoNotAllowVias(True); z.SetDoNotAllowTracks(False); z.SetDoNotAllowPads(False); z.SetDoNotAllowFootprints(False)
        s = pcbnew.LSET()
        for l in (pcbnew.F_Cu, pcbnew.B_Cu): s.AddLayer(l)
        z.SetLayerSet(s); o = z.Outline(); o.NewOutline()
        for x, y in ((x1, y1), (x2, y1), (x2, y2), (x1, y2)): o.Append(x, y)
        b.Add(z)


def rules_for_the_router(file):
    """Two rules of check.py that KiCad's net classes cannot say, written into the router's file."""
    text = open(file).read()
    def group(name, nets, circuit, rule):
        nonlocal text
        start = text.index("(class kicad_default"); end = text.index("(circuit", start)
        head = text[start:end]
        for n in nets:
            head, found = re.subn(rf"(?<=\s)/{re.escape(n)}(?=\s)", "", head); assert found == 1, n
        text = text[:start] + f"(class {name} {' '.join('/' + n for n in nets)}\n      (circuit (use_via \"Via[0-3]_600:300_um\"){circuit})\n      (rule (width 200) (clearance 150){rule})\n    )\n    " + head + text[end:]
    # Touch lines 0.6 mm from other tracks before their resistors too, or a tap is felt twice. Only from tracks: the module's pads are closer together than that.
    group("TOUCH_MCU", [f"TOUCH{i + 1}_MCU" for i in range(D.TOUCHES)], "", " (clearance 600 (type wire_wire))")
    group("TOP_ONLY", ["VREF", "DAC_L", "DAC_R", "VIN_L", "VIN_R"], " (use_layer F.Cu)", "")      # next to the ground plane, not to the 3.3 V one
    open(file, "w").write(text)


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


def straighten_charge_pump():
    """The router likes to put the DAC's ground pin 3 into the only lane from pin 4 to its capacitor. Give CAPM the lane, ground a via under the chip."""
    chip = b.FindFootprintByReference("U4")
    cap = next(f for f in b.GetFootprints() if f.GetReference().startswith("C") and any(p.GetNetname() == "/CAPM" for p in f.Pads()))
    pin = {p.GetNumber(): p.GetPosition() for p in chip.Pads()}
    end = [p.GetPosition() for p in cap.Pads() if p.GetNetname() == "/CAPM"][0]
    x1, x2, y1, y2 = pin["3"].x - 100000, pin["5"].x - 150000, pin["3"].y - 1500000, end.y - 100000
    inside = lambda p: x1 <= p.x <= x2 and y1 <= p.y <= y2
    for t in list(b.GetTracks()):
        if t.GetNetname() == "/CAPM" or t.GetNetname() == "/GND" and (inside(t.GetStart()) or inside(t.GetEnd())):
            b.Delete(t)

    def track(net, *points):
        for p, q in zip(points, points[1:]):
            t = pcbnew.PCB_TRACK(b); t.SetStart(p); t.SetEnd(q); t.SetNet(b.FindNet(net)); t.SetWidth(pcbnew.FromMM(0.2)); t.SetLayer(pcbnew.F_Cu); b.Add(t)
    P = pcbnew.VECTOR2I
    track("/CAPM", pin["4"], P(pin["4"].x, end.y - (pin["4"].x - end.x)), end)
    ground = pump_ground()
    track("/GND", pin["3"], ground)
    v = pcbnew.PCB_VIA(b); v.SetPosition(ground); v.SetNet(b.FindNet("/GND")); v.SetWidth(pcbnew.FromMM(0.6)); v.SetDrill(pcbnew.FromMM(0.3)); b.Add(v)


def ground_microphone():
    """The router cannot handle the ring around the sound hole: connect it to the ground plane here."""
    ring = [p.GetPosition() for p in b.FindFootprintByReference("U9").Pads() if p.GetNumber() == "3"][0]
    end = microphone_ground()
    t = pcbnew.PCB_TRACK(b); t.SetStart(pcbnew.VECTOR2I(ring.x, ring.y + pcbnew.FromMM(0.1))); t.SetEnd(end); t.SetNet(b.FindNet("/GND")); t.SetWidth(pcbnew.FromMM(0.3)); t.SetLayer(pcbnew.F_Cu); b.Add(t)
    v = pcbnew.PCB_VIA(b); v.SetPosition(end); v.SetNet(b.FindNet("/GND")); v.SetWidth(pcbnew.FromMM(0.6)); v.SetDrill(pcbnew.FromMM(0.3)); b.Add(v)


def stitch():
    """Ground vias wherever all three ground layers have copper around the spot, closer along the edges."""
    filler = pcbnew.ZONE_FILLER(b)
    filler.Fill(b.Zones())
    ground = [z for z in b.Zones() if not z.GetIsRuleArea() and z.GetNetname() == "/GND"]
    gnd, r, n = b.FindNet("/GND"), 0.45, 0
    done = []
    spots = [(1.2 + i * 2.0, 1.2 + j * 2.0) for j in range(int(D.H / 2)) for i in range(int(D.W / 2))]
    edge = lambda x, y: min(x, y, D.W - x, D.H - y) < 3
    holes = [(p.GetPosition(), p.GetDrillSize()) for f in b.GetFootprints() for p in f.Pads()] + [(t.GetPosition(), mm(0.3, 0.3)) for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]
    holes = [(q.x / 1e6, q.y / 1e6, max(d.x, d.y) / 2e6) for q, d in holes if d.x]      # at least 0.45 mm must stay between two holes
    for x, y in sorted(spots, key=lambda s: not edge(*s)):
        if any((x - u) ** 2 + (y - v) ** 2 < (2.5 if edge(x, y) else 4.5) ** 2 for u, v in done):
            continue
        if any((x - u) ** 2 + (y - v) ** 2 < (r0 + 0.15 + 0.46) ** 2 for u, v, r0 in holes):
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
    (_, t1, lx, b1), = D.NOTCHES
    pts = [(k, m), (D.W - k, m), (D.W - m, k), (D.W - m, D.H - k),
           (D.W - k, D.H - m), (k, D.H - m), (m, D.H - k), (m, b1 + m), (lx + m, b1 + m), (lx + m, t1 - m), (m, t1 - m), (m, k)]
    for p, q in zip(pts, pts[1:] + pts[:1]):
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT); s.SetStart(mm(*p)); s.SetEnd(mm(*q)); s.SetLayer(pcbnew.Edge_Cuts); b.Add(s)
    for p in b.FindFootprintByReference("U9").Pads():
        if p.GetNumber() == "3":                    # ground_microphone() connects it; the router would retry for ever
            p.SetNetCode(0)
    for z in list(b.Zones()):                       # the router needs the two inner planes only
        if not z.GetIsRuleArea() and z.GetFirstLayer() in (pcbnew.F_Cu, pcbnew.B_Cu):
            b.Delete(z)
    reserve(pump_ground(), pcbnew.F_Cu, pcbnew.B_Cu)
    reserve(microphone_ground(), pcbnew.F_Cu, pcbnew.B_Cu)
    no_vias_beside_hidden_pads()
    assert pcbnew.ExportSpecctraDSN(b, f"out/{N}.dsn")
    rules_for_the_router(f"out/{N}.dsn")
    shuffle_nets(f"out/{N}.dsn", int(sys.argv[2]) if len(sys.argv) > 2 else 0)
else:
    assert pcbnew.ImportSpecctraSES(b, f"out/{N}.ses")
    for t in b.GetTracks():                         # the router narrows some stubs at fine pins more than the factory allows
        if t.GetClass() != "PCB_VIA" and t.GetWidth() < pcbnew.FromMM(0.15): t.SetWidth(pcbnew.FromMM(0.15))
    straighten_charge_pump()
    ground_microphone()
    stitch()
    pcbnew.SaveBoard(N + ".kicad_pcb", b)
    import generate
    generate.write_project()
