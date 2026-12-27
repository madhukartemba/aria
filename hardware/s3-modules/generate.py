#!/usr/bin/env python3
"""Draws the board described in design.py: schematic, footprints and placed board.

    ./generate.py                 # writes aria-modules.kicad_sch/.kicad_pcb/.kicad_pro and aria.pretty
    ./build.sh                    # the above, then routes, checks and exports (see there)

Needs KiCad 9 with its Python module (apt: kicad kicad-footprints kicad-symbols).
"""
import json, math, os, re, subprocess, sys, uuid
import pcbnew
import design as D
import models

os.chdir(os.path.dirname(os.path.abspath(__file__)))
NAME = "aria-modules"
FP_ROOT = os.environ.get("KICAD9_FOOTPRINT_DIR", "/usr/share/kicad/footprints").rstrip("/") + "/"
SYM_ROOT = os.environ.get("KICAD9_SYMBOL_DIR", "/usr/share/kicad/symbols").rstrip("/") + "/"
NS = uuid.UUID("b7d0a9e2-52c4-4a0e-8d5b-0c3f6d1e7a21")   # fixed, so that files only change when the design does


def uid(*what):
    return str(uuid.uuid5(NS, "/".join(map(str, what))))


def q(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


# ---- footprints of the modules -------------------------------------------------------------------

def module_footprint(name, m):
    out = [f'(footprint {q(name)} (version 20241229) (generator "aria") (layer "F.Cu") (attr through_hole)']
    x1, y1, x2, y2 = m["body"]
    for prop, y in (("Reference", y1 - 1.2), ("Value", y2 + 1.2)):
        layer = "F.SilkS" if prop == "Reference" else "F.Fab"
        out.append(f'(property {q(prop)} {q("REF**" if prop == "Reference" else name)} (at {(x1 + x2) / 2:.3f} {y:.3f} 0) '
                   f'(layer {q(layer)}) (effects (font (size 1 1) (thickness 0.15))))')
    for layer, w in (("F.SilkS", 0.15), ("F.Fab", 0.1)):
        y2 = m["body"][3] - (0.2 if name == "S3_PRO" and layer == "F.SilkS" else 0)      # its USB end is level with the board's edge
        out.append(f'(fp_rect (start {x1} {y1}) (end {x2} {y2}) (stroke (width {w}) (type {"dash" if layer == "F.SilkS" else "solid"})) '
                   f'(fill no) (layer {q(layer)}))')
    for text, x, y, *turn in m["notes"]:           # all lettering reads the right way up from the front
        out.append(f'(fp_text user {q(text)} (at {x} {y} {180 + sum(turn)}) (unlocked yes) (layer "F.SilkS") (effects (font (size 1.1 1.1) (thickness 0.16))))')
    xs = sorted({p[2] for p in m["pads"]})
    seen = set()
    for num, pin, x, y in m["pads"]:
        shape = "rect" if num == "1" else "circle"
        out.append(f'(pad {q(num)} thru_hole {shape} (at {x:.3f} {y:.3f}) (size 1.75 1.75) (drill 1.05) (layers "*.Cu" "*.Mask"))')
        if num in seen:
            continue
        seen.add(num)
        # Pin names next to the pads, towards the middle of the module.
        vertical = sum(1 for p in m["pads"] if p[2] == x) >= sum(1 for p in m["pads"] if p[3] == y)
        cx, cy = (x1 + x2) / 2, (y1 + y2) / 2
        same = [p for p in m["pads"] if p[0] == num]
        if vertical:
            left = x < cx
            tx, ty, rot = (x + 1.3, y, 0) if left else (min(p[2] for p in same) - 1.3, y, 0)
            just = "left" if left else "right"
        else:
            top = y < cy
            tx, ty, rot = (x, y + 1.3, 90) if top else (x, min(p[3] for p in same) - 1.3, 90)
            just = "right" if top else "left"
        just = {"left": "right", "right": "left"}[just]
        out.append(f'(fp_text user {q(pin)} (at {tx:.3f} {ty:.3f} {rot + 180}) (unlocked yes) (layer "F.SilkS") '
                   f'(effects (font (size 0.8 0.8) (thickness 0.12)) (justify {just})))')
        out.append(f'(fp_text user {q(pin)} (at {tx:.3f} {ty:.3f} {rot}) (unlocked yes) (layer "B.SilkS") '     # the same on the underside
                   f'(effects (font (size 0.8 0.8) (thickness 0.12)) (justify {just} mirror)))')
    out.append(")")
    return "\n".join(out)


def jack_footprint():
    x1, y1, x2, y2 = D.JACK_BODY
    font = "(effects (font (size 1 1) (thickness 0.15)))"
    out = ['(footprint "PJ-324M" (version 20241229) (generator "aria") (layer "F.Cu") (attr through_hole)',
           f'(property "Reference" "REF**" (at 0 {y2 + 1.2} 0) (layer "F.SilkS") {font})',
           f'(property "Value" "PJ-324M" (at 0 {y2 / 2} 0) (layer "F.Fab") {font})']
    for layer, w in (("F.SilkS", 0.12), ("F.Fab", 0.1)):
        out.append(f'(fp_poly (pts (xy {x1} {y1 + 0.5}) (xy {x1} {y2}) (xy {x2} {y2}) (xy {x2} {y1 + 0.5})) '
                   f'(stroke (width {w}) (type solid)) (fill no) (layer {q(layer)}))')
    out.append(f'(fp_rect (start -3 {-D.JACK_BARREL}) (end 3 0) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))')
    for num, _, x, y, wide, slot in D.JACK_PADS:
        size, drill = ((slot + 0.9, 1.9), (slot, 0.9)) if wide else ((1.9, slot + 0.9), (0.9, slot))
        out.append(f'(pad {q(num)} thru_hole oval (at {x} {y}) (size {size[0]} {size[1]}) (drill oval {drill[0]} {drill[1]}) (layers "*.Cu" "*.Mask"))')
    return "\n".join(out) + "\n)\n"


def write_footprints():
    os.makedirs("aria.pretty", exist_ok=True)
    for name, m in D.MODULES.items():
        open(f"aria.pretty/{name}.kicad_mod", "w").write(module_footprint(name, m) + "\n")
    open("aria.pretty/PJ-324M.kicad_mod", "w").write(jack_footprint())
    open("fp-lib-table", "w").write('(fp_lib_table\n  (version 7)\n  (lib (name "aria")(type "KiCad")(uri "${KIPRJMOD}/aria.pretty")(options "")(descr "Modules on the board"))\n)\n')
    open("sym-lib-table", "w").write('(sym_lib_table\n  (version 7)\n  (lib (name "aria")(type "KiCad")(uri "${KIPRJMOD}/aria.kicad_sym")(options "")(descr "Modules on the board"))\n)\n')


# ---- schematic --------------------------------------------------------------------------------------

G = 2.54


def box_symbol(name, left, right):
    """A box with (number, name) pins on both sides; returns the text and pin positions."""
    rows = max(len(left), len(right), 1)
    w = 5 * G if not right else 9 * G
    h = (rows + 1) * G
    top = round(rows / 2) * G
    pins, pos = [], {}
    for side, x, rot in ((left, -w / 2 - G, 0), (right, w / 2 + G, 180)):
        for i, (num, pin) in enumerate(side):
            y = top - i * G
            pins.append(f'(pin passive line (at {x:.2f} {y:.2f} {rot}) (length {G}) (name {q(pin)} (effects (font (size 1.27 1.27)))) '
                        f'(number {q(num)} (effects (font (size 1.27 1.27)))))')
            pos[num] = (x, y, rot)
    text = (f'(symbol {{lib}} (exclude_from_sim no) (in_bom yes) (on_board yes) '
            f'(property "Reference" "U" (at 0 {top + 2 * G:.2f} 0) (effects (font (size 1.27 1.27)))) '
            f'(property "Value" {q(name)} (at 0 {top - h - G:.2f} 0) (effects (font (size 1.27 1.27)))) '
            f'(property "Footprint" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes))) '
            f'(property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes))) '
            f'(symbol {q(name + "_0_1")} (rectangle (start {-w / 2:.2f} {top + G:.2f}) (end {w / 2:.2f} {top - h:.2f}) '
            f'(stroke (width 0.254) (type default)) (fill (type background)))) '
            f'(symbol {q(name + "_1_1")} {" ".join(pins)}))')
    return text, pos, top + 2 * G, top - h - G


def library_symbol(name):
    """Definition of a two-pin part from KiCad's Device library."""
    s = open(SYM_ROOT + "Device.kicad_sym").read()
    i = s.index(f'(symbol "{name}"')
    depth, j, quoted = 0, i, False
    while True:
        c = s[j]
        if c == '"' and s[j - 1] != "\\":
            quoted = not quoted
        elif not quoted:
            depth += (c == "(") - (c == ")")
        j += 1
        if depth == 0:
            break
    body = s[i:j]
    pos = {}
    for m in re.finditer(r'\(pin \w+ \w+\s*\(at ([-\d.]+) ([-\d.]+) (\d+)\).*?\(number "(\w+)"', body, re.S):
        pos[m[4]] = (float(m[1]), float(m[2]), int(m[3]))
    return body.replace(f'(symbol "{name}"', "(symbol {lib}", 1), pos


DEVICE = {"R": "R", "LED": "LED"}


def write_schematic():
    libs, items, root = {}, [], uid("sheet")

    def label(net, x, y, rot, just):
        items.append(f'(label {q(net)} (at {x:.2f} {y:.2f} {rot}) (effects (font (size 1.27 1.27)) (justify {just} bottom)) (uuid {q(uid("label", net, x, y))}))')

    def wire(x1, y1, x2, y2):
        items.append(f'(wire (pts (xy {x1:.2f} {y1:.2f}) (xy {x2:.2f} {y2:.2f})) (stroke (width 0) (type default)) (uuid {q(uid("wire", x1, y1, x2, y2))}))')

    def place(ref, part, lib, pos, x, y, above, below):
        props = [("Reference", ref, above, False), ("Value", part["value"], below, False),
                 ("Footprint", part["fp"], 0, True), ("Datasheet", "", 0, True), ("Note", part.get("note", ""), 0, True)]
        two = part["kind"] in DEVICE
        above, below = (3.8, -3.8) if part["kind"] == "LED" else (above, below)
        txt = []
        for k, v, dy, hide in props:
            px, py = (x + 3, y - dy) if two else (x, y - dy)
            txt.append(f'(property {q(k)} {q(v)} (at {px:.2f} {py:.2f} 0) (effects (font (size 1.27 1.27)) '
                       f'{"(justify left)" if two else ""}{" (hide yes)" if hide else ""}))')
        pins = " ".join(f'(pin {q(n)} (uuid {q(uid(ref, "pin", n))}))' for n in pos)
        items.append(f'(symbol (lib_id {q(lib)}) (at {x:.2f} {y:.2f} 0) (unit 1) (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no) '
                     f'(uuid {q(uid(ref))}) {" ".join(txt)} {pins} '
                     f'(instances (project {q(NAME)} (path {q("/" + root)} (reference {q(ref)}) (unit 1)))))')
        for num, (px, py, rot) in pos.items():
            sx, sy = x + px, y - py
            net = part["nets"].get(num)
            if not net:
                items.append(f'(no_connect (at {sx:.2f} {sy:.2f}) (uuid {q(uid(ref, "nc", num))}))')
            elif rot == 0:
                wire(sx - G, sy, sx, sy); label(net, sx - G, sy, 180, "right")
            elif rot == 180:
                wire(sx, sy, sx + G, sy); label(net, sx + G, sy, 0, "left")
            else:                                  # vertical two-pin part: 270 = top, 90 = bottom
                ey = sy - G if rot == 270 else sy + G
                wire(sx, sy, sx, ey); label(net, sx, ey, 0, "left")

    grid = lambda v: round(v / G) * G
    # Modules on top, connectors in the middle, small parts below.
    x = 45
    for ref in ("U1", "U2", "U3", "U4", "U5"):
        part = D.PARTS[ref]
        name = part["fp"].split(":")[1]
        pads, seen = [], set()
        for num, pin, *_ in D.MODULES[name]["pads"]:
            if num not in seen:
                seen.add(num); pads.append((num, pin))
        half = {"S3_PRO": 22, "ESP32_30PIN": 15, "PCM1808_MODULE": 6, "GY_PCM5102": 6, "GY_302": 5}[name]
        text, pos, above, below = box_symbol(name, pads[:half], pads[half:])
        libs["aria:" + name] = text
        place(ref, part, "aria:" + name, pos, grid(x), grid(60), above, below)
        x += 80
    x = 40
    for ref, part in D.PARTS.items():
        if part["kind"] != "CONN":
            continue
        name = "CONN_" + "_".join(part["names"]).replace("+", "")
        text, pos, above, below = box_symbol(name, [(str(i + 1), n) for i, n in enumerate(part["names"])], [])
        libs["aria:" + name] = text
        place(ref, part, "aria:" + name, pos, grid(x), grid(130), above, below)
        x += 40
    x, y = 30, 170
    for ref, part in D.PARTS.items():
        if part["kind"] not in DEVICE:
            continue
        name = DEVICE[part["kind"]]
        text, pos = library_symbol(name)
        libs["Device:" + name] = text
        place(ref, part, "Device:" + name, pos, grid(x), grid(y), 1.3, -1.3)
        x += 42
        if x > 380:
            x, y = 30, y + 32
    notes = "\\n".join(f"{r}: {p['note']}" for r, p in D.PARTS.items() if p.get("note"))
    items.append(f'(text {q("NOTES").replace("NOTES", notes)} (exclude_from_sim no) (at 30 245 0) (effects (font (size 1.5 1.5)) (justify left)) (uuid {q(uid("notes"))}))')

    symbols = "\n".join(t.replace("{lib}", q(k)) for k, t in libs.items())
    open(NAME + ".kicad_sch", "w").write(
        f'(kicad_sch (version 20250114) (generator "aria") (generator_version "9.0") (uuid {q(root)}) (paper "A3")\n'
        f'(title_block (title "Aria: S3-PRO and modules") (rev "A") (comment 1 "Generated by hardware/s3-modules/generate.py"))\n'
        f'(lib_symbols\n{symbols}\n)\n' + "\n".join(items) + '\n(sheet_instances (path "/" (page "1")))\n(embedded_fonts no)\n)\n')
    own = "\n".join(t.replace("{lib}", q(k.split(":")[1])) for k, t in libs.items() if k.startswith("aria:"))
    open("aria.kicad_sym", "w").write(f'(kicad_symbol_lib (version 20241209) (generator "aria") (generator_version "9.0")\n{own}\n)\n')


# ---- project file: design rules ------------------------------------------------------------------------

def write_project():
    def cls(name, track, prio):
        return {"name": name, "clearance": 0.2, "track_width": track, "via_diameter": 0.8, "via_drill": 0.3, "priority": prio,
                "bus_width": 12, "wire_width": 6, "line_style": 0, "microvia_diameter": 0.3, "microvia_drill": 0.1,
                "diff_pair_gap": 0.25, "diff_pair_width": 0.2, "diff_pair_via_gap": 0.25,
                "pcb_color": "rgba(0, 0, 0, 0.000)", "schematic_color": "rgba(0, 0, 0, 0.000)"}
    json.dump({
        "meta": {"filename": NAME + ".kicad_pro", "version": 3},
        "board": {"design_settings": {"rules": {
            "min_clearance": 0.2, "min_resolved_spokes": 1, "min_track_width": 0.2, "min_via_diameter": 0.6, "min_through_hole_diameter": 0.3,
            "min_copper_edge_clearance": 0.4, "min_hole_clearance": 0.25, "min_hole_to_hole": 0.25, "min_via_annular_width": 0.25}}},
        "net_settings": {"classes": [cls("Default", 0.3, 2147483647)] + [cls(n, w, i) for i, (n, w) in enumerate(D.POWER_NETS.items())], "meta": {"version": 4},
                         "netclass_patterns": [{"netclass": n, "pattern": p + n} for n in D.POWER_NETS for p in ("", "/")]},
    }, open(NAME + ".kicad_pro", "w"), indent=2)


# ---- board ------------------------------------------------------------------------------------------------

def mm(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(float(x)), pcbnew.FromMM(float(y)))


def netlist():
    """Nets of every pin as KiCad reads them from the schematic."""
    subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml", "-o", "out/net.xml", NAME + ".kicad_sch"],
                   check=True, stdout=subprocess.DEVNULL)
    import xml.etree.ElementTree as ET
    out = {}
    for net in ET.parse("out/net.xml").getroot().iter("net"):
        for node in net.iter("node"):
            out[node.get("ref"), node.get("pin")] = net.get("name")
    return out


def write_board():
    os.makedirs("out", exist_ok=True)
    nets = netlist()
    for ref, part in D.PARTS.items():              # the schematic says what design.py says
        for num, net in part["nets"].items():
            got = nets.get((ref, num), "")
            assert (got.lstrip("/") == net) if net else got.startswith("unconnected"), (ref, num, net, got)

    b = pcbnew.NewBoard(NAME + ".kicad_pcb")
    b.SetCopperLayerCount(2)
    codes = {}
    for name in sorted(set(nets.values())):
        n = pcbnew.NETINFO_ITEM(b, name)
        b.Add(n)
        codes[name] = n
    root = uid("sheet")
    for ref, part in D.PARTS.items():
        lib, name = part["fp"].split(":")
        f = pcbnew.FootprintLoad("aria.pretty" if lib == "aria" else FP_ROOT + lib + ".pretty", name)
        assert f, part["fp"]
        f.SetFPID(pcbnew.LIB_ID(lib, name))
        f.SetReference(ref)
        f.SetValue(part["value"])
        f.SetPath(pcbnew.KIID_PATH("/" + uid(ref)))
        f.SetSheetname("/"); f.SetSheetfile(NAME + ".kicad_sch")
        b.Add(f)
        x, y, rot = part["at"]
        f.SetPosition(mm(x, y))
        f.SetOrientationDegrees(rot)
        for p in f.Pads():
            net = nets.get((ref, p.GetNumber()))
            if net:
                p.SetNet(codes[net])
        style_texts(b, f, ref, part)
        for g in list(f.GraphicalItems()):         # nothing printed beyond the edge: board makers would take the board for larger
            if g.GetLayer() == pcbnew.F_SilkS and g.GetClass() == "PCB_SHAPE":
                box = g.GetBoundingBox()
                if box.GetTop() < 200000 or box.GetBottom() > (D.BOARD_H - 0.05) * 1e6 and not part["kind"] == "MODULE":
                    g.SetLayer(pcbnew.F_Fab)
        for g in f.GraphicalItems():               # no lettering upside down on modules that are turned
            if g.GetClass() == "PCB_TEXT" and part["kind"] == "MODULE" and round(g.GetTextAngleDegrees()) % 360 == (180 if g.GetLayer() == pcbnew.B_SilkS else 0):
                g.SetTextAngleDegrees(g.GetTextAngleDegrees() + 180)
                g.SetHorizJustify(-g.GetHorizJustify())
        f.Models().clear()
        if models.shape_of(part):
            m = pcbnew.FP_3DMODEL()
            m.m_Filename = "${KIPRJMOD}/aria.3dshapes/" + models.shape_of(part) + ".wrl"
            f.Models().append(m)
    for i, (x, y) in enumerate(D.HOLES):
        f = pcbnew.FootprintLoad(FP_ROOT + "MountingHole.pretty", "MountingHole_3.2mm_M3")
        f.SetFPID(pcbnew.LIB_ID("MountingHole", "MountingHole_3.2mm_M3"))
        f.SetReference(f"H{i + 1}"); f.SetValue("M3")
        f.SetAttributes(pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES | pcbnew.FP_BOARD_ONLY)
        f.Reference().SetVisible(False); f.Value().SetVisible(False)
        b.Add(f)
        f.SetPosition(mm(x, y))

    outline(b)
    for area in D.KEEPOUT:
        z = zone(b, area)
        z.SetIsRuleArea(True)
        z.SetDoNotAllowTracks(True); z.SetDoNotAllowVias(True); z.SetDoNotAllowCopperPour(True)
        z.SetDoNotAllowPads(False); z.SetDoNotAllowFootprints(False)
        z.SetLayerSet(pcbnew.LSET.AllCuMask(2))
        z.SetZoneName("antenna")
    for area in D.GROUND_ONLY_FRONT:
        z = zone(b, area)
        z.SetIsRuleArea(True)
        z.SetDoNotAllowTracks(True); z.SetDoNotAllowVias(False); z.SetDoNotAllowCopperPour(False)
        z.SetDoNotAllowPads(False); z.SetDoNotAllowFootprints(False)
        z.SetLayer(pcbnew.F_Cu)
        z.SetZoneName("audio")
    marks(b)
    makeable(b)
    b.BuildConnectivity()
    pcbnew.SaveBoard(NAME + ".kicad_pcb", b)


def makeable(b):
    """What ordinary board makers ask for (Robu, 2026): 0.25 mm of copper round every hole, print in lines of 0.153 mm and letters 1 mm high."""
    ring, line, height = (pcbnew.FromMM(v) for v in (0.25, 0.16, 1.0))
    printed = (pcbnew.F_SilkS, pcbnew.B_SilkS)
    items = list(b.GetDrawings())
    for f in b.GetFootprints():
        items += list(f.GraphicalItems())
        for p in f.Pads():
            size, hole = p.GetSize(pcbnew.F_Cu), p.GetDrillSize()
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH:
                x, y = max(size.x, hole.x + 2 * ring), max(size.y, hole.y + 2 * ring)
                if x > size.x and size.y > size.x:       # the plugs' long pads: as much shorter as they get wider, which keeps the tracks beside them clear
                    y -= x - size.x
                p.SetSize(pcbnew.F_Cu, pcbnew.VECTOR2I(x, y))
    for g in items:
        if g.GetLayer() not in printed:
            continue
        if g.GetClass() == "PCB_TEXT":
            size = max(g.GetTextHeight(), height)
            g.SetTextSize(pcbnew.VECTOR2I(size, size)); g.SetTextThickness(max(g.GetTextThickness(), line))
        elif 0 < g.GetWidth() < line:
            g.SetWidth(line)


def marks(b):
    """Names and lettering, in the style of hardware/s31. On top everything reads the right way up from the front."""
    def text(t, x, y, size, back=True):
        s = pcbnew.PCB_TEXT(b)
        s.SetText(t); s.SetPosition(mm(x, y)); s.SetLayer(pcbnew.B_SilkS if back else pcbnew.F_SilkS)
        s.SetTextSize(mm(size, size)); s.SetTextThickness(pcbnew.FromMM(size * 0.15)); s.SetMirrored(back); s.SetTextAngleDegrees(0 if back else 180)
        b.Add(s)

    def logo(name, ref, x, y, back):
        f = pcbnew.FootprintLoad("aria.pretty", name)
        f.SetFPID(pcbnew.LIB_ID("aria", name)); f.SetReference(ref)
        f.SetAttributes(pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES | pcbnew.FP_BOARD_ONLY)
        f.Reference().SetVisible(False); f.Value().SetVisible(False)
        b.Add(f)
        f.SetPosition(mm(x, y))
        if back:
            f.Flip(f.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
        else:
            f.SetOrientationDegrees(180)

    def wordmark(x, y, h, width, back):
        """ARIA in thin lines, the A without its bar, as on the display's start screen."""
        turn = lambda pts: [(x - u * h, y + v * h if back else y - v * h) for u, v in pts]
        bowl = [(0.37 + 0.29 * math.sin(k * math.pi / 12), -0.21 - 0.29 * math.cos(k * math.pi / 12)) for k in range(13)]
        a, gap = [(-0.46, 0.5), (0, -0.5), (0.46, 0.5)], 0.62
        for shift, letter in ((-(0.33 + gap * 1.5 + 0.46), [a]),
                              (-(0.33 + gap / 2), [[(0, 0.5), (0, -0.5), *bowl, (0, 0.08)], [(0.36, 0.08), (0.68, 0.5)]]),
                              (0.33 + gap / 2, [[(0, -0.5), (0, 0.5)]]),
                              (0.33 + gap * 1.5 + 0.46, [a])):
            for part in letter:
                points = turn([(u + shift, v) for u, v in part])
                for p, q in zip(points, points[1:]):
                    s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT)
                    s.SetStart(mm(*p)); s.SetEnd(mm(*q)); s.SetWidth(pcbnew.FromMM(width)); s.SetLayer(pcbnew.B_SilkS if back else pcbnew.F_SilkS)
                    b.Add(s)

    # top: between the plugs and the ESP32, where no module covers it
    wordmark(50.2, 14.5, 2.7, 0.42, False)
    logo("MadhukarTemba_Logo", "LOGO1", *D.LOGO, False)
    # underside: the name in the empty space in front of the antennas, all on one axis
    x = 72.0
    wordmark(x, 14.4, 5.0, 0.7, True)
    text("HI-FI STREAMER", x, 19.4, 1.7)
    text("aria.madhukartemba.in", x, 22.6, 1.35)
    text(f"S3 + MODULES  \u00b7  REV {D.REVISION}  \u00b7  {D.DATE.upper()}", x, 25.1, 1.0)
    logo("MadhukarTemba_Logo_Small", "LOGO2", 81.9, 52.5, True)
    for name, tx, ty, size in (("S3-PRO", 81.9, 60.0, 1.5), ("PCM1808", 17.4, 54.8, 1.5), ("LINE-IN ADC", 17.4, 57.2, 1.0), ("PCM5102", 17.4, 30.3, 1.3), ("DAC", 17.4, 32.5, 1.0),
                               ("GY-302", 7.6, 9.0, 1.3), ("LIGHT SENSOR", 7.6, 11.2, 0.9), ("ESP32", 50.2, 48.0, 1.5), ("BLUETOOTH", 50.2, 50.4, 1.0),
                               ("OPTICAL", D.OPTICAL_X, D.BOARD_H - 9.0, 1.1), ("LED", 10.4, 1.7, 0.9), ("USB-C", 81.9, D.BOARD_H - 3.0, 1.3), ("POWER 5 V", 81.9, D.BOARD_H - 5.2, 1.0)):
        text(name, tx, ty, size)


def style_texts(b, f, ref, part):
    """Reference and value (or connector and pin names) readable on the board."""
    f.Value().SetVisible(False)
    f.Reference().SetTextSize(mm(0.9, 0.9)); f.Reference().SetTextThickness(pcbnew.FromMM(0.14))
    if part["kind"] == "MODULE":
        f.Reference().SetVisible(False)            # its name is printed
        return
    pads = list(f.Pads())
    cx = sum(p.GetPosition().x for p in pads) / len(pads) / 1e6
    cy = sum(p.GetPosition().y for p in pads) / len(pads) / 1e6

    def add(text, x, y, size=0.9, rot=0, back=False):        # on top it reads the right way up from the front
        t = pcbnew.PCB_TEXT(b)
        t.SetText(text); t.SetPosition(mm(x, y)); t.SetLayer(pcbnew.B_SilkS if back else pcbnew.F_SilkS); t.SetTextAngleDegrees(rot if back else rot + 180)
        t.SetMirrored(back)
        t.SetTextSize(mm(size, size)); t.SetTextThickness(pcbnew.FromMM(size * 0.15))
        b.Add(t)
    f.Reference().SetVisible(False)
    x, y, _ = part["at"]
    if "JST" in part["fp"]:                        # its name behind it; pin names in front of it and on the underside
        for p, n in zip(sorted(pads, key=lambda p: int(p.GetNumber())), part["names"]):
            for back in (False, True):
                add(n, p.GetPosition().x / 1e6, y - (3.0 if back else 4.7), 0.9, 90, back)
        add(part["value"], cx, y + 3.1, 0.95)
        add(part["value"], cx, y - 5.4, 1.0, back=True)
    elif "PJ-324M" in part["fp"]:
        add(part["value"], x + 0.5, y - 4.0, 0.9)
        add(part["value"], x, y - 4.2, 1.0, back=True)
    elif part["value"] == "IO0":
        add("IO0", x, y + 3.1, 0.95)
        add("IO0", x, y - 3.0, 0.9, 90, back=True)
    elif ref == "D2":
        add("LED", x + 3.75, y, 0.9)
        add("K", x + 1.5, y, 0.9)
    elif part["kind"] == "LED":
        add("OPTICAL", x + 1.27, y + 8.2, 0.9)
        add("K", x - 1.6, y, 0.9)
    else:
        add(f'{part["value"]}', cx, cy, 0.9, part["at"][2])


def outline(b):
    f, k, w, h = D.CORNER_FRONT, D.CORNER_BACK, D.BOARD_W, D.BOARD_H
    segs = [((f, 0), (w - f, 0)), ((w, f), (w, h - k)), ((w - k, h), (k, h)), ((0, h - k), (0, f))]
    arcs = [((w - f, f), (w - f, 0)), ((w - k, h - k), (w, h - k)), ((k, h - k), (k, h)), ((f, f), (0, f))]
    for a, e in segs:
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT); s.SetStart(mm(*a)); s.SetEnd(mm(*e))
        s.SetLayer(pcbnew.Edge_Cuts); s.SetWidth(pcbnew.FromMM(0.1)); b.Add(s)
    for c, st in arcs:
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_ARC); s.SetCenter(mm(*c)); s.SetStart(mm(*st))
        s.SetArcAngleAndEnd(pcbnew.EDA_ANGLE(90, pcbnew.DEGREES_T)); s.SetLayer(pcbnew.Edge_Cuts); s.SetWidth(pcbnew.FromMM(0.1)); b.Add(s)


def zone(b, area):
    x1, y1, x2, y2 = area
    z = pcbnew.ZONE(b)
    p = z.Outline(); p.NewOutline()
    for x, y in ((x1, y1), (x2, y1), (x2, y2), (x1, y2)):
        p.Append(mm(x, y))
    b.Add(z)
    return z


if __name__ == "__main__":
    write_footprints()
    models.write_wrl()
    write_schematic()
    write_project()
    write_board()
    write_project()        # saving a board rewrites the project file
    print("schematic and board written")
