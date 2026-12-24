"""Rebuilds the board from the files the factory gets (Gerber and drill) and compares its connections with the schematic. Also distances,
rings around the holes, solder mask and paste. Independent of KiCad's own check, which looks at the board file. gerber.py [folder or zip]"""
import ctypes as C, math, os, re, subprocess, sys, tempfile, zipfile
from collections import defaultdict
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.abspath(__file__)); OUT = HERE + "/../out/sim"; N = "aria-s31"
src = sys.argv[1] if len(sys.argv) > 1 else HERE + f"/../preview/jlcpcb/{N}-gerbers.zip"
tmp = tempfile.TemporaryDirectory()
if src.endswith(".zip"): zipfile.ZipFile(src).extractall(tmp.name); src = tmp.name
S, W, H = 50, 66, 68                       # pixels per mm; size of the picture in mm, the board begins at 2, 2
OX, OY = 2, 2
bad = []
px = lambda x, y: ((x + OX) * S, (-y + OY) * S)


def number(expr, args):
    return float(eval(re.sub(r"\$(\d+)", lambda m: repr(args[int(m[1]) - 1]), expr)))


def gerber(name):
    """picture of a layer, [(ref.pin, x, y)] of the pads flashed on it"""
    text = open(f"{src}/{N}-{name}").read()
    img = Image.new("L", (W * S, H * S), 0); d = ImageDraw.Draw(img)
    macros, tools, pads = {}, {}, []
    x = y = 0.0; tool = None; mode = 1; region = False; ring = []; pin = None
    def poly(points): d.polygon([px(*p) for p in points], fill=1)
    def disc(cx, cy, r): a, b = px(cx, cy); r *= S; d.ellipse([a - r, b - r, a + r, b + r], fill=1)
    def bar(p, q, w):
        L = math.dist(p, q) or 1e-9; nx, ny = (q[1] - p[1]) / L * w / 2, -(q[0] - p[0]) / L * w / 2
        poly([(p[0] + nx, p[1] + ny), (q[0] + nx, q[1] + ny), (q[0] - nx, q[1] - ny), (p[0] - nx, p[1] - ny)])
    def flash(cx, cy):
        kind, a = tools[tool]
        if kind == "C": disc(cx, cy, a[0] / 2)
        elif kind == "R": poly([(cx + i * a[0] / 2, cy + j * a[1] / 2) for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1))])
        elif kind == "O":
            r = min(a[:2]) / 2; e = ((a[0] / 2 - r), (a[1] / 2 - r))
            for i in (-1, 1): disc(cx + i * e[0], cy + i * e[1], r)
            bar((cx - e[0], cy - e[1]), (cx + e[0], cy + e[1]), 2 * r)
        else:
            for line in macros[kind]:
                v = [number(t, a) for t in line.split(",")]
                turn = math.radians(v[-1]); rot = lambda u, w: (cx + u * math.cos(turn) - w * math.sin(turn), cy + u * math.sin(turn) + w * math.cos(turn))
                if v[0] == 1: disc(*(rot(v[3], v[4]) if len(v) > 5 else (cx + v[3], cy + v[4])), v[2] / 2)
                elif v[0] == 4: poly([rot(v[3 + 2 * i], v[4 + 2 * i]) for i in range(int(v[2]) + 1)])
                elif v[0] == 20: bar(rot(v[3], v[4]), rot(v[5], v[6]), v[2])
                else: sys.exit(f"{name}: macro primitive {v[0]} not known")
    def arc(p, q, i, j):
        c = (p[0] + i, p[1] + j); r = math.hypot(i, j); a, b = math.atan2(p[1] - c[1], p[0] - c[0]), math.atan2(q[1] - c[1], q[0] - c[0])
        if mode == 2 and b >= a: b -= 2 * math.pi
        if mode == 3 and b <= a: b += 2 * math.pi
        n = max(2, int(abs(b - a) * r / 0.02)); return [(c[0] + r * math.cos(a + (b - a) * k / n), c[1] + r * math.sin(a + (b - a) * k / n)) for k in range(1, n)] + [q]
    for m in re.finditer(r"%([^%]*)%|([^*%]*)\*", text):
        if m[1] is not None:
            c = m[1].replace("\n", "").rstrip("*")
            if c.startswith("AM"):
                parts = c[2:].split("*"); macros[parts[0]] = [p for p in parts[1:] if p and not p.startswith("0 ")]
            elif c.startswith("ADD"):
                k = re.match(r"ADD(\d+)([A-Za-z_]\w*),?(.*)", c); tools[int(k[1])] = (k[2], [float(v) for v in k[3].split("X")] if k[3] else [])
            elif c.startswith("TO.P,"): pin = ".".join(c.split(",")[1:3])
            elif c.startswith("TD"): pin = None if c in ("TD", "TD.P") else pin
            elif c.startswith("LP") and c != "LPD": sys.exit(f"{name}: {c} not known")
            continue
        c = m[2].strip()
        if not c or c.startswith("G04"): continue
        if c in ("G36", "G37"):
            if c == "G37" and len(ring) > 2: poly(ring)
            region = c == "G36"; ring = []; continue
        k = re.match(r"(?:G0?([123]))?(?:X(-?\d+))?(?:Y(-?\d+))?(?:I(-?\d+))?(?:J(-?\d+))?(?:D0?(\d+))?$", c)
        if not k: 
            if c in ("G75", "M02", "G90", "G71"): continue
            sys.exit(f"{name}: {c} not known")
        if k[1]: mode = int(k[1])
        if k[6] and int(k[6]) >= 10: tool = int(k[6]); continue
        if not k[6]: continue
        q = (int(k[2]) / 1e6 if k[2] else x, int(k[3]) / 1e6 if k[3] else y); op = int(k[6])
        if op == 3:
            flash(*q)
            if pin: pads.append((pin, *q))
        elif op == 2:
            if region and len(ring) > 2: poly(ring)
            ring = [q]
        else:
            way = [q] if mode == 1 else arc((x, y), q, int(k[4] or 0) / 1e6, int(k[5] or 0) / 1e6)
            if region: ring += way
            else:
                r = tools[tool][1][0] / 2; p = (x, y)
                for t in way: bar(p, t, 2 * r); disc(*p, r); p = t
                disc(*p, r)
        x, y = q
    return img, pads


def drills(name):
    tools, out, tool, mode, start = {}, [], None, None, None
    for line in open(f"{src}/{N}-{name}.drl"):
        if m := re.match(r"T(\d+)C([\d.]+)", line): tools[m[1]] = float(m[2])
        elif m := re.match(r"T(\d+)$", line.strip()): tool = m[1]
        elif m := re.match(r"(?:G0?([01]))?X(-?[\d.]+)Y(-?[\d.]+)(?:G85X(-?[\d.]+)Y(-?[\d.]+))?", line):
            p = (float(m[2]), float(m[3]))
            if m[4] or m[1] == "1":                              # a slot
                q = (float(m[4]), float(m[5])) if m[4] else p; p = p if m[4] else start
                n = max(1, int(math.dist(p, q) / 0.05)); out += [(p[0] + (q[0] - p[0]) * i / n, p[1] + (q[1] - p[1]) * i / n, tools[tool] / 2) for i in range(n + 1)]
            elif m[1] != "0": out.append((*p, tools[tool] / 2))
            start = p
    return out


L = [gerber(n) for n in ("F_Cu.gtl", "In1_Cu.g1", "In2_Cu.g2", "B_Cu.gbl")]
names = ("top", "ground", "3.3 V", "bottom")
plated, bare = drills("PTH"), drills("NPTH")
mask = {s: gerber(n)[0] for s, n in (("top", "F_Mask.gts"), ("bottom", "B_Mask.gbs"))}
paste, paste_pads = gerber("F_Paste.gtp")
whole = [img.copy() for img, _ in L]
for img, _ in L:                                                 # the drill takes the copper away
    d = ImageDraw.Draw(img)
    for x, y, r in plated + bare: a, b = px(x, y); d.ellipse([a - r * S, b - r * S, a + r * S, b + r * S], fill=0)

os.makedirs(OUT, exist_ok=True)
subprocess.run(["cc", "-O2", "-shared", "-fPIC", "-o", OUT + "/gerber.so", HERE + "/gerber.c", "-lm"], check=True)
lib = C.CDLL(OUT + "/gerber.so"); lib.apart.restype = C.c_double
w, h = W * S, H * S; layer = C.c_int * (w * h)
label = (C.c_int * (4 * w * h))()
flat = [v for x, y, r in plated for v in (*px(x, y), r * S)]
lib.islands(b"".join(img.tobytes() for img, _ in L), 4, w, h, (C.c_double * len(flat))(*flat), len(plated), label)
at = lambda l, x, y: label[l * w * h + int(px(x, y)[1]) * w + int(px(x, y)[0])]

# ---- the schematic's nets against the islands of copper
cli = os.environ.get("KICAD_CLI") or next((p for p in ("/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli",) if os.path.exists(p)), "kicad-cli")
subprocess.run([cli, "sch", "export", "netlist", "--format", "kicadxml", "-o", tmp.name + "/net.xml", HERE + f"/../{N}.kicad_sch"], check=True, stdout=subprocess.DEVNULL)
import xml.etree.ElementTree as ET
net = {f"{n.get('ref')}.{n.get('pin')}": e.get("name") for e in ET.parse(tmp.name + "/net.xml").getroot().iter("net") for n in e.iter("node")}
isle, seen = defaultdict(set), defaultdict(set)
for l, (_, pads) in enumerate(L):
    for pin, x, y in pads:
        if pin not in net or l in (1, 2): continue
        v = at(l, x, y)
        if not v:                                                # a hole in the middle: look at its ring
            v = next((q for k in range(24) for r in (0.35, 0.45, 0.55, 0.65, 0.8, 0.95) if (q := at(l, x + r * math.cos(k * math.pi / 12), y + r * math.sin(k * math.pi / 12)))), 0)
        if not v: bad.append(f"{pin}: no copper at its place"); continue
        isle[net[pin]].add(v); seen[v].add(net[pin])
found = {pin for _, pads in L for pin, *_ in pads}
missing = sorted(p for p in net if p not in found)
for n, v in isle.items():
    if len(v) > 1: bad.append(f"{n} is in {len(v)} pieces")
for v, n in seen.items():
    if len(n) > 1: bad.append("joined: " + ", ".join(sorted(n)))
if missing: bad.append("pins of the schematic without a pad: " + ", ".join(missing))
print(f"{len(plated)} plated and {len(bare)} other drill positions; {len(set(net) & found)} of {len(net)} pins found, {len(isle)} nets: each one is one piece of copper and none touch" if not bad else "connections: see below")

# ---- distances. The picture draws everything up to one pixel too big, so they read as much as 0.04 mm too small: 0.15 between copper shows as 0.11.
# JLCPCB, four layers: 0.09 mm between copper, 0.2 to the edge, ring 0.13. The holes for the USB socket's pegs are 0.18 mm from its own ground pads in every library.
where = (C.c_int * 2)()
def apart(a, b, r):
    v = lib.apart(a, b, w, h, C.c_int(int(r * S)), where); return (v / S if v < 1e8 else math.inf), (where[0] / S - OX, where[1] / S - OY)
def whole_layer(l): return (C.c_int * (w * h)).from_buffer(label, l * w * h * 4)
edge, _ = gerber("Edge_Cuts.gm1"); edge = layer(*[-1 if v else 0 for v in edge.tobytes()])
off = Image.new("L", (w, h), 0); d = ImageDraw.Draw(off)
for x, y, r in bare: a, b = px(x, y); d.ellipse([a - r * S, b - r * S, a + r * S, b + r * S], fill=1)
off = layer(*[-1 if v else 0 for v in off.tobytes()])
for l, n in enumerate(names):
    a, p = apart(whole_layer(l), whole_layer(l), 0.3); e, q = apart(whole_layer(l), edge, 0.8); o, s = apart(whole_layer(l), off, 0.5)
    print(f"  {n:7s} copper to other copper {a:.2f} mm at ({p[0]:.1f}, {p[1]:.1f}); to the edge {e + 0.025:.2f} at ({q[0]:.1f}, {q[1]:.1f}); to a hole without plating {o:.2f}")
    if a < 0.09: bad.append(f"{n}: copper only {a:.2f} mm apart at {p}")
    if e < 0.2: bad.append(f"{n}: copper only {e:.2f} mm from the edge at {q}")
    if o < 0.13: bad.append(f"{n}: copper only {o:.2f} mm from a hole at {s}")
thin = []
for x, y, r in plated:
    for l in (0, 3):
        ok = next((g for g in range(30, 4, -1) if all(whole[l].getpixel(tuple(int(c) for c in px(x + (r + g / 100) * math.cos(k * math.pi / 18), y + (r + g / 100) * math.sin(k * math.pi / 18)))) for k in range(36))), 0)
        thin.append((ok / 100, round(x, 1), round(-y, 1)))
print("  (all distances read up to 0.04 mm too small)")
print(f"  narrowest ring around a plated hole {min(thin)[0]:.2f} mm at ({min(thin)[1]}, {min(thin)[2]})")
if min(thin)[0] < 0.13: bad.append(f"ring of {min(thin)[0]} mm")

# ---- solder mask: free over every pad with paste, never over two nets at once, bridges between openings wide enough to stay (0.1 mm)
for pin, x, y in paste_pads:
    if not mask["top"].getpixel(tuple(int(c) for c in px(x, y))): bad.append(f"{pin}: paste under the solder mask")
one = C.c_double * 3
for l, s in ((0, "top"), (3, "bottom")):
    openings = (C.c_int * (w * h))(); lib.islands(mask[s].tobytes(), 1, w, h, one(), 0, openings)
    under = defaultdict(set)
    for o, c in zip(openings, whole_layer(l)):
        if o and c: under[o].add(c)
    names_of = {v: "/".join(n) for v, n in seen.items()}
    for o, c in under.items():
        if len(c) > 1: i = list(openings).index(o); bad.append(f"{s}: one mask opening over {[names_of.get(v, '?') for v in c]} at ({i % w / S - OX:.1f}, {i // w / S - OY:.1f})")
    a, p = apart(openings, openings, 0.3)
    print(f"  {s:7s} solder mask: {len(set(openings)) - 1} openings, narrowest bridge between two {a:.2f} mm at ({p[0]:.1f}, {p[1]:.1f})")
print("\n".join("BAD: " + x for x in bad) or "factory files: ok"); sys.exit(bool(bad))
