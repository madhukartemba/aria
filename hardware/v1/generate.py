#!/usr/bin/env python3
"""Draws the v1 board described in design.py: schematic, footprints and placed board.

    ./generate.py        # aria-v1.kicad_sch, .kicad_pcb, .kicad_pro
    ./build.sh           # the above, then routes, checks and exports

Small parts are placed next to the pin they serve by place_small_parts(). Needs KiCad 9.
"""
import json, math, os, re, subprocess, sys, uuid
import pcbnew
import design as D

os.chdir(os.path.dirname(os.path.abspath(__file__)))
NAME = "aria-v1"


def library(kind, variable):
    """Where KiCad's own footprints or symbols are: $KICAD9_FOOTPRINT_DIR / $KICAD9_SYMBOL_DIR, or the usual place on Linux or macOS."""
    places = [os.environ.get(variable), "/usr/share/kicad/" + kind, "/Applications/KiCad/KiCad.app/Contents/SharedSupport/" + kind]
    for p in places:
        if p and os.path.isdir(p):
            return p.rstrip("/") + "/"
    sys.exit(f"KiCad's {kind} not found, set {variable} (docs/setup.md)")


FP_ROOT, SYM_ROOT = library("footprints", "KICAD9_FOOTPRINT_DIR"), library("symbols", "KICAD9_SYMBOL_DIR")
NS = uuid.UUID("0b1c7a52-5f8e-4a55-8c43-0e7f3f6a2b22")
G = 2.54


def uid(*what):
    return str(uuid.uuid5(NS, "/".join(map(str, what))))


def q(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


def mm(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(float(x)), pcbnew.FromMM(float(y)))


# ---- pins from KiCad's libraries ---------------------------------------------------------------------

def parse(s):
    st = [[]]
    for m in re.finditer(r'"(?:[^"\\]|\\.)*"|[()]|[^\s()]+', s):
        x = m.group()
        if x == "(": st.append([])
        elif x == ")": y = st.pop(); st[-1].append(y)
        else: st[-1].append(x[1:-1] if x[0] == '"' else x)
    return st[0][0]


_libs = {}


def library_pins(symbol):
    """[(number, name)] of library:name, or of a plain list of names."""
    if isinstance(symbol, list):
        return [(str(i + 1), n) for i, n in enumerate(symbol)]
    lib, name = symbol.split(":")
    if lib not in _libs:
        _libs[lib] = {e[1]: e for e in parse(open(SYM_ROOT + lib + ".kicad_sym").read()) if isinstance(e, list) and e[0] == "symbol"}
    sub = lambda e, k: [x for x in e if isinstance(x, list) and x[0] == k]
    e = _libs[lib][name]
    if sub(e, "extends"):
        return library_pins(lib + ":" + sub(e, "extends")[0][1])
    out = [(sub(p, "number")[0][1], sub(p, "name")[0][1]) for u in sub(e, "symbol") for p in sub(u, "pin")]
    return sorted(out, key=lambda p: [int(t) if t.isdigit() else t for t in re.findall(r"\d+|\D+", "0" + p[0] if p[0][0].isdigit() else p[0])])


for ref, part in D.PARTS.items():
    if part["kind"] == "IC":
        part["pins"] = library_pins(part["symbol"])
        names = {n for _, n in part["pins"]}
        assert set(part["by_name"]) <= names, (ref, set(part["by_name"]) - names)
        part["nets"] = {num: part["by_name"].get(n) for num, n in part["pins"]}
    elif part["kind"] in ("TOUCH", "TP"):
        part["pins"] = [("1", part["kind"])]
    else:
        part["pins"] = [("1", "1"), ("2", "2")]


# ---- own footprints --------------------------------------------------------------------

def write_footprints():
    font = "(effects (font (size 0.8 0.8) (thickness 0.12)))"
    out = ['(footprint "TOUCH_SPRING" (version 20241229) (generator "aria") (layer "F.Cu") (attr through_hole)',
           f'(property "Reference" "REF**" (at 0 -4 0) (layer "F.Fab") {font})', f'(property "Value" "TOUCH" (at 0 4 0) (layer "F.Fab") {font})',
           '(fp_circle (center 0 0) (end 3.1 0) (stroke (width 0.12) (type solid)) (fill no) (layer "F.SilkS"))',
           '(fp_circle (center 0 0) (end 3.4 0) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))',
           '(pad "1" thru_hole circle (at 0 0) (size 2.2 2.2) (drill 1.0) (layers "*.Cu" "*.Mask"))']
    open("aria.pretty/TOUCH_SPRING.kicad_mod", "w").write("\n".join(out) + "\n)\n")
    # OLED module, display up, pins on the left. Origin: centre of the visible area, 18.81 mm from the pins' edge and 0.8 mm off the middle.
    out = ['(footprint "OLED_091_MODULE" (version 20241229) (generator "aria") (layer "F.Cu") (attr through_hole)',
           f'(property "Reference" "REF**" (at -14 0.8 90) (layer "F.Fab") {font})', f'(property "Value" "OLED" (at 0 0 0) (layer "F.Fab") {font})',
           '(fp_rect (start -18.81 -5.2) (end 19.19 6.8) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))',
           '(fp_rect (start -11.19 -2.79) (end 11.19 2.79) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))',
           '(fp_rect (start -18.81 -5.2) (end 19.19 6.8) (stroke (width 0.12) (type dash)) (fill no) (layer "F.SilkS"))',
           '(fp_rect (start -18.81 -4.4) (end -15.8 6.0) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))']
    for i in range(4):
        out.append(f'(pad "{i + 1}" thru_hole {"rect" if i == 0 else "circle"} (at -17.31 {4.61 - 2.54 * i:.2f}) (size 1.8 1.8) (drill 1.0) (layers "*.Cu" "*.Mask"))')
    open("aria.pretty/OLED_091_MODULE.kicad_mod", "w").write("\n".join(out) + "\n)\n")
    # Test pad on the underside
    out = ['(footprint "TEST_PAD" (version 20241229) (generator "aria") (layer "F.Cu") (attr smd exclude_from_pos_files exclude_from_bom)',
           f'(property "Reference" "REF**" (at 0 -1.4 0) (layer "F.Fab") (hide yes) {font})', f'(property "Value" "TP" (at 0 1.4 0) (layer "F.Fab") (hide yes) {font})',
           '(pad "1" smd circle (at 0 0) (size 1.5 1.5) (layers "B.Cu" "B.Mask"))']
    open("aria.pretty/TEST_PAD.kicad_mod", "w").write("\n".join(out) + "\n)\n")
    # Light sensor lying on its side (datasheet VEML7700-TR, page 8). It looks towards -y; seen from there pin 1 is on the left (page 1).
    out = ['(footprint "VEML7700_SIDE" (version 20241229) (generator "aria") (layer "F.Cu") (attr smd)',
           f'(property "Reference" "REF**" (at 0 -2.4 0) (layer "F.Fab") {font})', f'(property "Value" "VEML7700" (at 0 2.6 0) (layer "F.Fab") {font})',
           '(fp_rect (start -3.4 -1.35) (end 3.4 1) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))',
           '(fp_circle (center 2.8 1.5) (end 2.9 1.5) (stroke (width 0.2) (type solid)) (fill no) (layer "F.SilkS"))',
           '(fp_rect (start -3.6 -1.45) (end 3.6 1.65) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))']
    out += [f'(pad "{i + 1}" smd rect (at {1.905 - 1.27 * i:.3f} 0.7) (size 0.7 1.4) (layers "F.Cu" "F.Paste" "F.Mask"))' for i in range(4)]
    open("aria.pretty/VEML7700_SIDE.kicad_mod", "w").write("\n".join(out) + "\n)\n")
    # Button for the edge (datasheet YTS-A002-2, same shape as TS-A002 on esp_click). It is pressed from -y.
    out = ['(footprint "BUTTON_SIDE" (version 20241229) (generator "aria") (layer "F.Cu") (attr smd)',
           f'(property "Reference" "REF**" (at 0 3 0) (layer "F.Fab") {font})', f'(property "Value" "BUTTON" (at 0 4 0) (layer "F.Fab") {font})',
           '(fp_rect (start -2.4 -1.3) (end 2.4 1.3) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))',
           '(fp_rect (start -0.95 -2.1) (end 0.95 -1.3) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))',
           '(fp_rect (start -3.2 -1.4) (end 3.2 2.15) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))']
    for x in (-1, 1):
        out.append(f'(pad "" np_thru_hole circle (at {0.85 * x} 0) (size 0.75 0.75) (drill 0.75) (layers "*.Cu" "*.Mask"))')
        out.append(f'(pad "" smd rect (at {2.475 * x} -0.35) (size 0.95 1.1) (layers "F.Cu" "F.Paste" "F.Mask"))')
        out.append(f'(pad "{1 if x < 0 else 2}" smd rect (at {1.7 * x} 1.35) (size 0.6 1.1) (layers "F.Cu" "F.Paste" "F.Mask"))')
    open("aria.pretty/BUTTON_SIDE.kicad_mod", "w").write("\n".join(out) + "\n)\n")
    open("fp-lib-table", "w").write('(fp_lib_table\n  (version 7)\n  (lib (name "aria")(type "KiCad")(uri "${KIPRJMOD}/aria.pretty")(options "")(descr ""))\n)\n')
    open("sym-lib-table", "w").write('(sym_lib_table\n  (version 7)\n  (lib (name "aria")(type "KiCad")(uri "${KIPRJMOD}/aria.kicad_sym")(options "")(descr ""))\n)\n')


# ---- schematic ---------------------------------------------------------------------------------------------

def box_symbol(name, pins):
    half = (len(pins) + 1) // 2 if len(pins) > 5 else len(pins)
    left, right = pins[:half], pins[half:]
    rows, w = max(len(left), len(right)), (9 if right else 5) * G
    h, top = (rows + 1) * G, round(rows / 2) * G
    out, pos = [], {}
    for side, x, rot in ((left, -w / 2 - G, 0), (right, w / 2 + G, 180)):
        for i, (num, pin) in enumerate(side):
            y = top - i * G
            out.append(f'(pin passive line (at {x:.2f} {y:.2f} {rot}) (length {G}) (name {q(pin)} (effects (font (size 1.27 1.27)))) '
                       f'(number {q(num)} (effects (font (size 1.27 1.27)))))')
            pos[num] = (x, y, rot)
    text = (f'(symbol {{lib}} (exclude_from_sim no) (in_bom yes) (on_board yes) '
            f'(property "Reference" "U" (at 0 {top + 2 * G:.2f} 0) (effects (font (size 1.27 1.27)))) '
            f'(property "Value" {q(name)} (at 0 {top - h - G:.2f} 0) (effects (font (size 1.27 1.27)))) '
            f'(property "Footprint" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes))) '
            f'(property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes))) '
            f'(symbol {q(name + "_0_1")} (rectangle (start {-w / 2:.2f} {top + G:.2f}) (end {w / 2:.2f} {top - h:.2f}) '
            f'(stroke (width 0.254) (type default)) (fill (type background)))) (symbol {q(name + "_1_1")} {" ".join(out)}))')
    return text, pos, top + 2 * G, top - h - G


def device_symbol(name):
    s = open(SYM_ROOT + "Device.kicad_sym").read()
    i = s.index(f'(symbol "{name}"')
    depth, j, quoted = 0, i, False
    while True:
        c = s[j]
        if c == '"' and s[j - 1] != "\\": quoted = not quoted
        elif not quoted: depth += (c == "(") - (c == ")")
        j += 1
        if depth == 0: break
    body = s[i:j]
    pos = {m[4]: (float(m[1]), float(m[2]), int(m[3])) for m in
           re.finditer(r'\(pin \w+ \w+\s*\(at ([-\d.]+) ([-\d.]+) (\d+)\).*?\(number "(\w+)"', body, re.S)}
    return body.replace(f'(symbol "{name}"', "(symbol {lib}", 1), pos


DEVICE = {"R": "R", "C": "C", "F": "Polyfuse", "L": "L", "FB": "FerriteBead", "LED": "LED", "D": "D"}


def write_schematic():
    libs, items, root = {}, [], uid("sheet")
    grid = lambda v: round(v / G) * G

    def label(net, x, y, rot, just):
        items.append(f'(label {q(net)} (at {x:.2f} {y:.2f} {rot}) (effects (font (size 1.27 1.27)) (justify {just} bottom)) (uuid {q(uid("l", net, x, y))}))')

    def wire(*c):
        items.append('(wire (pts (xy %.2f %.2f) (xy %.2f %.2f)) (stroke (width 0) (type default)) (uuid %s))' % (*c, q(uid("w", *c))))

    def place(ref, part, lib, pos, x, y, above, below):
        two = lib.startswith("Device:")
        props = [("Reference", ref, above, False), ("Value", part["value"], below, False), ("Footprint", part["fp"], 0, True),
                 ("Datasheet", "", 0, True), ("LCSC", part["lcsc"], 0, True), ("Note", part["note"], 0, True)]
        txt = " ".join(f'(property {q(k)} {q(v)} (at {x + (3 if two else 0):.2f} {y - dy:.2f} 0) (effects (font (size 1.27 1.27)) '
                       f'{"(justify left)" if two else ""}{" (hide yes)" if hide else ""}))' for k, v, dy, hide in props)
        pins = " ".join(f'(pin {q(n)} (uuid {q(uid(ref, "pin", n))}))' for n in pos)
        items.append(f'(symbol (lib_id {q(lib)}) (at {x:.2f} {y:.2f} 0) (unit 1) (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no) '
                     f'(uuid {q(uid(ref))}) {txt} {pins} (instances (project {q(NAME)} (path {q("/" + root)} (reference {q(ref)}) (unit 1)))))')
        for num, (px, py, rot) in pos.items():
            sx, sy, net = x + px, y - py, part["nets"].get(num)
            if not net:
                items.append(f'(no_connect (at {sx:.2f} {sy:.2f}) (uuid {q(uid(ref, "nc", num))}))')
            elif rot == 0: wire(sx - G, sy, sx, sy); label(net, sx - G, sy, 180, "right")
            elif rot == 180: wire(sx, sy, sx + G, sy); label(net, sx + G, sy, 0, "left")
            else:
                ey = sy - G if rot == 270 else sy + G
                wire(sx, sy, sx, ey); label(net, sx, ey, 0, "left")

    # Chips and connectors in rows on top, small parts in a grid below.
    boxes = [(r, p) for r, p in D.PARTS.items() if p["kind"] not in DEVICE]
    boxes.sort(key=lambda rp: -len(rp[1]["pins"]))
    x, y, tall = 40, 25, 0
    for ref, part in boxes:
        name = re.sub(r"[^A-Za-z0-9]+", "_", part["value"] if part["kind"] == "IC" else part["kind"])
        text, pos, above, below = box_symbol(name, part["pins"])
        libs["aria:" + name] = text
        if x > 555: x, y, tall = 40, y + tall + 14, 0
        place(ref, part, "aria:" + name, pos, grid(x), grid(y + above), above, below)
        tall = max(tall, above - below)
        x += 62 if len(part["pins"]) > 5 else 44
    x, y = 25, y + tall + 25
    for ref, part in D.PARTS.items():
        if part["kind"] in DEVICE:
            name = DEVICE[part["kind"]]
            text, pos = device_symbol(name)
            libs["Device:" + name] = text
            place(ref, part, "Device:" + name, pos, grid(x), grid(y), 1.3, -1.3)
            x += 36
            if x > 570: x, y = 25, y + 25
    symbols = "\n".join(t.replace("{lib}", q(k)) for k, t in libs.items())
    open(NAME + ".kicad_sch", "w").write(
        f'(kicad_sch (version 20250114) (generator "aria") (generator_version "9.0") (uuid {q(root)}) (paper "A2")\n'
        f'(title_block (title "Aria {D.VERSION}") (date {q(D.DATE)}) (rev {q(D.VERSION)}) (comment 1 "Generated by hardware/v1/generate.py"))\n'
        f'(lib_symbols\n{symbols}\n)\n' + "\n".join(items) + '\n(sheet_instances (path "/" (page "1")))\n(embedded_fonts no)\n)\n')
    own = "\n".join(t.replace("{lib}", q(k.split(":")[1])) for k, t in libs.items() if k.startswith("aria:"))
    open("aria.kicad_sym", "w").write(f'(kicad_symbol_lib (version 20241209) (generator "aria") (generator_version "9.0")\n{own}\n)\n')


def write_project():
    def cls(name, track, prio, clearance=0.15):
        return {"name": name, "clearance": clearance, "track_width": track, "via_diameter": 0.6, "via_drill": 0.3, "priority": prio,
                "bus_width": 12, "wire_width": 6, "line_style": 0, "microvia_diameter": 0.3, "microvia_drill": 0.1,
                "diff_pair_gap": 0.15, "diff_pair_width": 0.2, "diff_pair_via_gap": 0.25,
                "pcb_color": "rgba(0, 0, 0, 0.000)", "schematic_color": "rgba(0, 0, 0, 0.000)"}
    json.dump({"meta": {"filename": NAME + ".kicad_pro", "version": 3},
               "board": {"design_settings": {"rules": {
                   "min_clearance": 0.13, "min_resolved_spokes": 1, "min_track_width": 0.15, "min_via_diameter": 0.5, "min_through_hole_diameter": 0.2,
                   "min_copper_edge_clearance": 0.3, "min_hole_clearance": 0.28, "min_hole_to_hole": 0.45, "min_via_annular_width": 0.15,
                   "min_text_height": 0.7, "min_text_thickness": 0.08}}},
               "net_settings": {"classes": [cls("Default", 0.2, 2147483647)] + [cls(n, w, i) for i, (n, w) in enumerate(D.WIDTHS.items())] +
                                           [cls(n, 0.2, 100 + i, c) for i, (n, c) in enumerate(D.QUIET.items())],
                                "meta": {"version": 4}, "netclass_patterns": [{"netclass": n, "pattern": p + n} for n in [*D.WIDTHS, *D.QUIET] for p in ("", "/")]}},
              open(NAME + ".kicad_pro", "w"), indent=2)


# ---- board -----------------------------------------------------------------------------------------------------

def netlist():
    subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml", "-o", "out/net.xml", NAME + ".kicad_sch"],
                   check=True, stdout=subprocess.DEVNULL)
    import xml.etree.ElementTree as ET
    return {(n.get("ref"), n.get("pin")): net.get("name") for net in ET.parse("out/net.xml").getroot().iter("net") for n in net.iter("node")}


MODULES = ("U1", "U2")
PLANES = ("GND", "+3V3")


def courtyard(f, ref):
    """Occupied rectangle on the board (x1, y1, x2, y2)."""
    if ref in MODULES:
        bbs = [g.GetBoundingBox() for g in f.GraphicalItems() if g.GetLayer() == pcbnew.F_Fab and g.GetClass() == "PCB_SHAPE"]
        x1, y1 = min(b.GetX() for b in bbs), min(b.GetY() for b in bbs)
        x2, y2 = max(b.GetRight() for b in bbs), max(b.GetBottom() for b in bbs)
        m = 800000
        return ((x1 - m) / 1e6, (y1 - m) / 1e6, (x2 + m) / 1e6, (y2 + m) / 1e6)
    f.BuildCourtyardCaches()
    b = f.GetCourtyard(pcbnew.F_CrtYd).BBox()
    if b.GetWidth() == 0:
        b = f.GetBoundingBox(False)
    return (b.GetX() / 1e6, b.GetY() / 1e6, b.GetRight() / 1e6, b.GetBottom() / 1e6)


def overlap(a, b, gap=0.0):
    return a[0] < b[2] + gap and b[0] < a[2] + gap and a[1] < b[3] + gap and b[1] < a[3] + gap


def place_small_parts(fps):
    """Greedy: every small part goes to the free spot with the shortest connections near its pin."""
    boxes = {r: courtyard(f, r) for r, f in fps.items() if "at" in D.PARTS[r] and D.PARTS[r]["kind"] != "TP"}
    circles = [(x, y, D.SCREW_HEAD / 2 + 0.6) for x, y in D.HOLES]
    for r, f in fps.items():
        if D.PARTS[r]["kind"] == "TOUCH":
            p = [p for p in f.Pads() if p.GetNumber() == "1" and abs(p.GetFPRelativePosition().y) < 10000][0].GetPosition()
            circles.append((p.x / 1e6, p.y / 1e6, D.SPRING_ROOM))
    pads = {}                                      # net -> positions of pads already placed
    def note(ref):
        for p in fps[ref].Pads():
            pads.setdefault(D.PARTS[ref]["nets"].get(p.GetNumber()), []).append((ref, p.GetPosition().x / 1e6, p.GetPosition().y / 1e6))
    for r in boxes:
        note(r)
    total = 0
    todo = [r for r, p in D.PARTS.items() if "near" in p and "at" not in p]
    # Capacitors that stabilise a chip come first and closest, then the rest in order.
    rank = lambda r: (0 if D.PARTS[r]["kind"] == "C" and D.PARTS[r]["value"] in ("100n", "1u", "2u2") else 1 if D.PARTS[r]["kind"] == "C" else 2, todo.index(r))
    for ref in sorted(todo, key=rank):
        part, f = D.PARTS[ref], fps[ref]
        aref, anum = part["near"]
        anchor = [p.GetPosition() for p in fps[aref].Pads() if p.GetNumber() == anum][0] if aref in boxes else None
        assert anchor is not None, (ref, "anchor not placed yet", aref)
        ax, ay = anchor.x / 1e6, anchor.y / 1e6
        best = None
        for rot in (0, 90, 180, 270):
            f.SetOrientationDegrees(rot)
            f.SetPosition(mm(0, 0))
            c = courtyard(f, ref)
            offs = [(part["nets"][p.GetNumber()], p.GetPosition().x / 1e6, p.GetPosition().y / 1e6) for p in f.Pads()]
            for ix in range(-52, 53):
                for iy in range(-52, 53):
                    x, y = round((ax + ix * 0.25) * 4) / 4, round((ay + iy * 0.25) * 4) / 4
                    b = (c[0] + x, c[1] + y, c[2] + x, c[3] + y)
                    if b[0] < 0.7 or b[1] < 0.7 or b[2] > D.W - 0.7 or b[3] > D.H - 0.7:
                        continue
                    cost = 0.25 * math.hypot(x - ax, y - ay)
                    for net, ox, oy in offs:
                        spots = [math.hypot(x + ox - px, y + oy - py) for r2, px, py in pads.get(net, [])]
                        to_anchor = math.hypot(x + ox - ax, y + oy - ay) if D.PARTS[aref]["nets"].get(anum) == net else None
                        if net == "GND":
                            continue
                        d = to_anchor if to_anchor is not None else (min(spots) if spots else 0)
                        cost += d * (1.6 if part["kind"] == "C" else 1.0)
                    if best and cost >= best[0]:
                        continue
                    if overlap(b, D.KEEP_FLAT):
                        continue
                    if min(b[0], D.W - b[2]) + min(b[1], D.H - b[3]) < 4.0:       # rounded corners
                        continue
                    if any(overlap(b, (nx1, ny1 - D.NOTCH_CLEAR, nx2, ny2 + D.NOTCH_CLEAR)) for nx1, ny1, nx2, ny2 in D.NOTCHES):
                        continue
                    if any(overlap(b, o) for o in boxes.values()):
                        continue
                    if any(math.hypot(max(b[0] - cx, 0, cx - b[2]), max(b[1] - cy, 0, cy - b[3])) < cr for cx, cy, cr in circles):
                        continue
                    best = (cost, x, y, rot)
        assert best, ("no room for", ref)
        f.SetOrientationDegrees(best[3]); f.SetPosition(mm(best[1], best[2]))
        boxes[ref] = courtyard(f, ref)
        note(ref)
        total += best[0]
    print(f"placed {len(todo)} small parts, cost {total:.0f}")
    return boxes


def write_board():
    nets = netlist()
    for ref, part in D.PARTS.items():
        for num, net in part["nets"].items():
            got = nets.get((ref, num), "")
            assert (got.lstrip("/") == net) if net else (got.startswith("unconnected") or not got), (ref, num, net, got)
    b = pcbnew.NewBoard(NAME + ".kicad_pcb")
    b.SetCopperLayerCount(4)
    b.SetLayerType(pcbnew.In1_Cu, pcbnew.LT_POWER); b.SetLayerType(pcbnew.In2_Cu, pcbnew.LT_POWER)
    codes = {}
    for name in sorted(set(nets.values())):
        codes[name] = pcbnew.NETINFO_ITEM(b, name); b.Add(codes[name])
    fps = {}
    for ref, part in D.PARTS.items():
        lib, name = part["fp"].split(":")
        f = pcbnew.FootprintLoad("aria.pretty" if lib == "aria" else FP_ROOT + lib + ".pretty", name)
        if ref == "U9":                            # sound hole: the datasheet asks for 0.6 to 1.0 mm, KiCad has 0.5
            for p in f.Pads():
                if p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                    p.SetDrillSize(mm(0.6, 0.6)); p.SetSize(mm(0.6, 0.6))
        if ref in MODULES:
            # KiCad keeps 15 mm around the antenna free, in the footprint itself: the cut-outs and antennas() take its place.
            for z in list(f.Zones()): f.Delete(z)
            for g in list(f.GraphicalItems()):
                if g.GetLayer() == pcbnew.F_CrtYd: f.Delete(g)
            r = pcbnew.PCB_SHAPE(f, pcbnew.SHAPE_T_RECT); r.SetStart(mm(-9.75, -13.0)); r.SetEnd(mm(9.75, 13.75))
            r.SetLayer(pcbnew.F_CrtYd); r.SetWidth(pcbnew.FromMM(0.05)); f.Add(r)
            for p in f.Pads():                     # heat vias: KiCad has 0.2 mm, below JLCPCB's standard 0.3 mm
                if 0 < p.GetDrillSize().x < pcbnew.FromMM(0.3): p.SetDrillSize(mm(0.3, 0.3)); p.SetSize(mm(0.61, 0.61) if ref == "U2" else mm(0.6, 0.6))      # U2: the ring must stay 0.15 mm
        assert f, part["fp"]
        if ref == "J9": f.Models().clear()         # bare holes, no pin header
        f.SetFPID(pcbnew.LIB_ID(lib, name)); f.SetReference(ref); f.SetValue(part["value"])
        f.SetPath(pcbnew.KIID_PATH("/" + uid(ref))); f.SetSheetname("/"); f.SetSheetfile(NAME + ".kicad_sch")
        b.Add(f); fps[ref] = f
        if "near" in part and not isinstance(part["near"][0], str):
            part["at"] = part.pop("near")
        if "at" in part:
            f.SetPosition(mm(*part["at"][:2])); f.SetOrientationDegrees(part["at"][2])
        numbers = {p.GetNumber() for p in f.Pads()}
        for num, net in part["nets"].items():
            assert not net or num in numbers, (ref, "no pad", num)
        for p in f.Pads():
            net = nets.get((ref, p.GetNumber()))
            if net: p.SetNet(codes[net])
    boxes = place_small_parts(fps)
    fixed = [r for r in boxes if "at" in D.PARTS[r]]
    for i, r in enumerate(fixed):
        for o in fixed[i + 1:]:
            if overlap(boxes[r], boxes[o]): print("  outlines overlap:", r, o)
    for ref, f in fps.items():
        style(b, f, ref, D.PARTS[ref])
    for i, (x, y) in enumerate(D.HOLES):
        f = pcbnew.FootprintLoad(FP_ROOT + "MountingHole.pretty", "MountingHole_3.2mm_M3")
        f.SetFPID(pcbnew.LIB_ID("MountingHole", "MountingHole_3.2mm_M3")); f.SetReference(f"H{i + 1}"); f.SetValue("M3")
        f.SetAttributes(pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES | pcbnew.FP_BOARD_ONLY)
        f.Reference().SetVisible(False); f.Value().SetVisible(False)
        b.Add(f); f.SetPosition(mm(x, y))
    outline(b)
    antennas(b)
    springs(b, fps)
    planes(b)
    marks(b)
    b.BuildConnectivity()
    pcbnew.SaveBoard(NAME + ".kicad_pcb", b)


def style(b, f, ref, part):
    f.Value().SetVisible(False)
    small = part["kind"] in ("R", "C", "FB", "LED", "D") or ref in ("U5", "U6", "L1", "J1", "J6", "J7", "J8", "J9")      # the last ones have a plain name instead, or none
    r = f.Reference()
    r.SetTextSize(mm(0.7, 0.7)); r.SetTextThickness(pcbnew.FromMM(0.11))
    if small:
        r.SetLayer(pcbnew.F_Fab)                   # no room on the board: see the assembly drawing
        r.SetPosition(f.GetPosition())
        r.SetTextSize(mm(0.5, 0.5)); r.SetTextThickness(pcbnew.FromMM(0.08))
    spot = {"U1": 0, "U2": 0, "U3": 0, "U4": 0, "U7": 0, "J6": -9, "J7": -9}     # no room beside them: on the part, shifted by so much
    if ref in spot or ref == "J8":
        x, y = part["at"][:2]
        r.SetPosition(mm(x, y + spot[ref]) if ref in spot else mm(x + 3.2, y)); r.SetTextAngleDegrees(0); r.SetKeepUpright(True)     # J8: behind it
    for item in f.GraphicalItems():                # KiCad's own ${REFERENCE} on the drawing layer would double it
        if item.GetClass() == "PCB_TEXT" and item.GetLayer() == pcbnew.F_Fab:
            item.SetVisible(False) if hasattr(item, "SetVisible") else None


def outline(b):
    """Every corner is an arc: a cutter cannot make sharp inside corners, and sharp outside ones break."""
    k, r, w, h = D.CORNER, D.NOTCH_RADIUS, D.W, D.H
    (_, t1, lx, b1), (rx, t2, _, b2) = D.NOTCHES
    corners = [(0, 0, k), (w, 0, k), (w, t2, r), (rx, t2, r), (rx, b2, r), (w, b2, r), (w, h, k), (0, h, k), (0, b1, r), (lx, b1, r), (lx, t1, r), (0, t1, r)]
    ends = []                                      # of each corner's arc: start, middle, end
    for i, (x, y, r) in enumerate(corners):
        (px, py, _), (nx, ny, _) = corners[i - 1], corners[(i + 1) % len(corners)]
        toward = lambda u, v: (x + r * ((u > x) - (u < x)), y + r * ((v > y) - (v < y)))
        a, e = toward(px, py), toward(nx, ny)
        c = (a[0] + e[0] - x, a[1] + e[1] - y)
        ends.append((a, (c[0] + (x - c[0]) * 0.5 ** 0.5, c[1] + (y - c[1]) * 0.5 ** 0.5), e))
    for i, (a, m, e) in enumerate(ends):
        arc = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_ARC); arc.SetArcGeometry(mm(*a), mm(*m), mm(*e))
        line = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT); line.SetStart(mm(*e)); line.SetEnd(mm(*ends[(i + 1) % len(ends)][0]))
        for s in (arc, line):
            s.SetLayer(pcbnew.Edge_Cuts); s.SetWidth(pcbnew.FromMM(0.1)); b.Add(s)


def antennas(b):
    for x1, y1, x2, y2 in D.NOTCHES:
        c = D.NOTCH_CLEAR
        z = zone(b, [(x1, y1 - c), (x2, y1 - c), (x2, y2 + c), (x1, y2 + c)])
        z.SetIsRuleArea(True); z.SetLayerSet(pcbnew.LSET.AllCuMask(4)); z.SetZoneName("antenna")
        z.SetDoNotAllowCopperPour(True); z.SetDoNotAllowVias(True); z.SetDoNotAllowTracks(True)
        z.SetDoNotAllowPads(False); z.SetDoNotAllowFootprints(False)


def zone(b, points):
    z = pcbnew.ZONE(b); o = z.Outline(); o.NewOutline()
    for x, y in points: o.Append(mm(x, y))
    b.Add(z)
    return z


def springs(b, fps):
    for ref, f in fps.items():
        if D.PARTS[ref]["kind"] != "TOUCH": continue
        p = [p for p in f.Pads() if p.GetNumber() == "1" and abs(p.GetFPRelativePosition().y) < 10000][0].GetPosition()
        circle = lambda r: [(p.x / 1e6 + r * math.cos(a * math.pi / 36), p.y / 1e6 + r * math.sin(a * math.pi / 36)) for a in range(72)]
        inner = circle(D.SPRING_TRACKS)
        own = [q.GetPosition().x / 1e6 for q in f.Pads() if q.GetNumber() == "1"]
        # No tracks on either side of the spring's own pads: its line comes in along them, nothing else crosses.
        for points, tracks in ((circle(D.SPRING_CLEAR), False), ([q for q in inner if q[0] < min(own) - 1.2], True), ([q for q in inner if q[0] > max(own) + 1.2], True)):
            z = zone(b, points)
            z.SetIsRuleArea(True); z.SetLayerSet(pcbnew.LSET.AllCuMask(4)); z.SetZoneName("spring")
            z.SetDoNotAllowCopperPour(True); z.SetDoNotAllowVias(True); z.SetDoNotAllowTracks(tracks)
            z.SetDoNotAllowPads(False); z.SetDoNotAllowFootprints(False)


def planes(b):
    m = 0.5
    rect = [(m, m), (D.W - m, m), (D.W - m, D.H - m), (m, D.H - m)]
    for layer, net in ((pcbnew.In1_Cu, "/GND"), (pcbnew.In2_Cu, "/+3V3"), (pcbnew.F_Cu, "/GND"), (pcbnew.B_Cu, "/GND")):
        z = zone(b, rect)
        z.SetLayer(layer); z.SetNet(b.FindNet(net))
        z.SetLocalClearance(pcbnew.FromMM(0.2)); z.SetMinThickness(pcbnew.FromMM(0.2))
        z.SetThermalReliefGap(pcbnew.FromMM(0.25)); z.SetThermalReliefSpokeWidth(pcbnew.FromMM(0.35))
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        z.SetZoneName({"/GND": "GND", "/+3V3": "3V3"}[net] + " " + b.GetLayerName(layer))


def marks(b):
    def text(t, x, y, size, back=False, rot=0, thick=None, left=False, right=False):
        s = pcbnew.PCB_TEXT(b); s.SetText(t); s.SetPosition(mm(x, y)); s.SetLayer(pcbnew.B_SilkS if back else pcbnew.F_SilkS)
        s.SetTextSize(mm(size, size)); s.SetTextThickness(pcbnew.FromMM(thick or max(size * 0.15, 0.15))); s.SetMirrored(back); s.SetTextAngleDegrees(rot)
        if left or right: s.SetHorizJustify(pcbnew.GR_TEXT_H_ALIGN_LEFT if left else pcbnew.GR_TEXT_H_ALIGN_RIGHT)
        b.Add(s)

    def logo(name, x, y, back):
        f = pcbnew.FootprintLoad("aria.pretty", name); f.SetFPID(pcbnew.LIB_ID("aria", name)); f.SetReference({"MadhukarTemba_Logo": "LOGO1", "MadhukarTemba_Logo_Small": "LOGO2"}.get(name) or ("LOGO3" if back else "LOGO4"))
        f.Reference().SetVisible(False); f.Value().SetVisible(False)
        f.SetAttributes(pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES | pcbnew.FP_BOARD_ONLY)
        b.Add(f); f.SetPosition(mm(x, y))
        if back: f.Flip(f.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
        else: f.SetOrientationDegrees(180)            # on top it reads the right way up from the front
    def line(points, width, back=False):
        for p, q in zip(points, points[1:]):
            s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_SEGMENT); s.SetStart(mm(*p)); s.SetEnd(mm(*q)); s.SetWidth(pcbnew.FromMM(width))
            s.SetLayer(pcbnew.B_SilkS if back else pcbnew.F_SilkS); b.Add(s)

    def wordmark(x, y, h, width, back):
        """ARIA in thin lines, the A without its bar. On top it reads the right way up from the front, like the logo."""
        turn = lambda pts: [(x - u * h, y + v * h if back else y - v * h) for u, v in pts]
        r, bowl = 0.29, [(0.66 - 0.29 + 0.29 * math.sin(k * math.pi / 12), -0.21 - 0.29 * math.cos(k * math.pi / 12)) for k in range(13)]
        a, gap = [(-0.46, 0.5), (0, -0.5), (0.46, 0.5)], 0.62
        for shift, letter in ((-(0.33 + gap * 1.5 + 0.46), [a]),
                              (-(0.33 + gap / 2), [[(0, 0.5), (0, -0.5), *bowl, (0, 0.08)], [(0.36, 0.08), (0.68, 0.5)]]),
                              (0.33 + gap / 2, [[(0, -0.5), (0, 0.5)]]),
                              (0.33 + gap * 1.5 + 0.46, [a])):
            for part in letter: line(turn([(u + shift, v) for u, v in part]), width, back)

    def group(title, x1, x2, y):
        """Heading of a row of test pads on the underside: the name, then a thin line to the end of the row (seen from below, x runs to the left)."""
        text(title, x2, y, 1.2, True, left=True)
        line([(x2 - 1.2 * len(title) - 0.7, y), (x1, y)], 0.15, True)

    cx = D.W / 2
    # top: name between the modules, logo behind the touch springs. All of it reads the right way up for somebody in front, for whom small y is "below"
    wordmark(cx, 23.9, 3.8, 0.5, False)
    text("HI-FI STREAMER", cx, 19.6, 1.25, False, 180, 0.17)
    # under the display: hidden when it lies on the board, there to read when it is in the case's front
    x, y = D.PARTS["DS1"]["at"][:2]
    for i, t in enumerate(D.PARTS["DS1"]["symbol"]):
        text(t, x - 15.3, y + 4.61 - 2.54 * i, 1.0, False, 180, right=True)
    for t, dy, size in (("DISPLAY", 4.0, 1.3), ("128 x 32", 1.7, 1.0), ("I2C 0x3C", -0.1, 1.0), (f"{D.VERSION}  {D.DATE}".upper(), -3.7, 1.0)):
        text(t, x - 4.0, y + dy, size, False, 180)
    text("MADHUKAR TEMBA", x + 10.8, y - 3.7, 1.2, False, 180)
    logo("MadhukarTemba_Logo_Small", cx, 58.3, False)
    # top: what is used from the back or the side
    x, y = D.PARTS["J8"]["at"][:2]
    for i, t in enumerate(("GND", "TX", "RX", "5V")):
        text(t, x + 2.4, y + 2.0 * i, 1.0, left=True)
    text("J8 DEBUG", x + 2.4, y - 2.4, 1.0, left=True)
    for ref, t in (("SW1", "RESET"), ("SW2", "BOOT")): text(t, D.PARTS[ref]["at"][0], D.H - 4.4, 1.0)
    for ref, t in (("J7", "LINE IN"), ("J6", "LINE OUT")): text(t, D.PARTS[ref]["at"][0] - 0.3, D.H - 6.0, 1.0)
    kx, ky = D.PARTS["J9"]["at"][:2]                           # wires to the knob, labelled on both sides
    text("KNOB", kx, ky - 2.3, 1.0); text("KNOB", kx, ky - 2.4, 1.2, True)
    for i, t in enumerate(D.PARTS["J9"]["symbol"]):
        text(t, kx + 1.9, ky + 2.54 * i, 1.0, left=True); text(t, kx - 1.5, ky + 2.54 * i, 1.0, True, left=True)
    # underside
    logo("MadhukarTemba_Logo", cx, 8.0, True)
    wordmark(cx, 17.2, 3.2, 0.45, True)
    line([(cx - 11, 20.4), (cx + 11, 20.4)], 0.15, True)
    text(f"REV {D.VERSION.lstrip('v')}  ·  {D.DATE.upper()}", cx, 22.6, 1.3, True)
    text("24-BIT · MULTIROOM · WIRELESS", cx, 25.1, 1.3, True)
    text("aria.madhukartemba.in", cx, 27.8, 1.5, True)
    text("MADHUKAR TEMBA", 20.7, 39.2, 1.1, True)
    text("J8 DEBUG", 1.2, 54.9, 1.1, True, right=True)
    for i, t in enumerate(("GND", "TX", "RX", "5V")):          # towards the edge: the test pads are on the other side
        text(t, x - 2.7, y + 2.0 * i, 1.0, True)
    x, y = D.PARTS["DS1"]["at"][:2]
    for i, t in enumerate(D.PARTS["DS1"]["symbol"]):
        text(t, x - 14.3, y + 4.61 - 2.54 * i, 1.0, True)
    text("DISPLAY", x - 15.4, y - 5.3, 1.2, True)
    for label, _, x, y in D.TEST:
        text(label, x, y + 1.75, 1.0, True)
    group("ESP32", 44.2, 62.3, 30.2); group("AUDIO", 30.2, 52.3, 53.7); group("USB + POWER", 10.0, 32.1, 59.5)
    text("S3", 18.4, 66.0, 1.2, True)
    text("5 V  2 A", D.PARTS["J1"]["at"][0], D.H - 3.5, 1.0, True)
    text("MIC", 68.8, 10.4, 1.2, True)
    for x, y, t in ((D.PARTS["J6"]["at"][0] - 0.9, 6.0, "LINE OUT"), (D.PARTS["J7"]["at"][0] - 0.9, 6.0, "LINE IN"), (D.PARTS["J1"]["at"][0], 1.7, "USB-C")):
        text(t, x, D.H - y, 1.2, True)


if __name__ == "__main__":
    write_footprints()
    write_schematic()
    write_project()
    write_board()
    write_project()
    print("schematic and board written")
