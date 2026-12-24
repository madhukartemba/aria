"""USB at 480 Mbit/s over the real pair: impedance along the way, and the eye at both ends against the templates of the USB 2.0 specification.
The two lines are taken as equal, so one of them against the middle is enough (odd mode). Assumed: 5 pF and 10 mm of line inside the S31 module,
0.4 pF for a via, 0.9 pF for a test pad with its line. The cable is not in it."""
import math, os, random, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE + "/.."); OUT = HERE + "/../out/sim"
from spice import run
import design as D
os.makedirs(OUT, exist_ok=True); subprocess.run(["cc", "-O2", "-o", OUT + "/pair", HERE + "/pair.c", "-lm"], check=True)
def pair(w, gap, h, er, side=0.2): return tuple(float(x) for x in subprocess.run([OUT + "/pair", *map(str, (w, gap, h, er, side))], capture_output=True, text=True, check=True).stdout.split())[1:]
jobs = {"as ordered": (.25, .15, .21, 4.4), "lines 10 % narrower, thicker board": (.225, .175, .23, 4.2), "lines 10 % wider, thinner board": (.275, .125, .19, 4.6)}
gaps = (.15, .25, .4, .7, 1.2)
with ThreadPoolExecutor(8) as ex:
    z = dict(zip(jobs, ex.map(lambda a: pair(*a), jobs.values()))); table = dict(zip(gaps, ex.map(lambda g: pair(.25, g, .21, 4.4), gaps)))
for n, (ohm, ps) in z.items(): print(f"  {n}: {ohm:.0f} ohm between the lines, {ps:.1f} ps/mm")

# ---- the way of D- from the socket to the module, in steps, with the distance to D+ at each
def lines(net): return [(w, p) for n, w, p in D.PAIR if n == net]
half = (D.PAIR_WIDTH + D.PAIR_GAP) / 2
at = {n: [(x, y) for m, x, y in D.PAIR_VIAS if m == n] for n in ("USB_DM", "USB_DP")}
def beside(points, by):
    out = []
    for i, p in enumerate(points):
        a, b = points[max(0, i - 1)], points[min(len(points) - 1, i + 1)]; L = math.dist(a, b); out.append((p[0] - (b[1] - a[1]) / L * by, p[1] + (b[0] - a[0]) / L * by))
    return out
signs = min((1, -1), key=lambda s: math.dist(beside(D.PAIR_MIDDLE, s * half)[0], at["USB_DM"][0]))
way = {"N": [*[x for x in lines("USB_N") if len(x[1]) > 6], lines("USB_DM")[0], ("B", [at["USB_DM"][0], *beside(D.PAIR_MIDDLE, signs * half), at["USB_DM"][1]]), lines("USB_DM")[1]],
       "P": [*[x for x in lines("USB_P") if len(x[1]) > 6], lines("USB_DP")[0], ("B", [at["USB_DP"][0], *beside(D.PAIR_MIDDLE, -signs * half), at["USB_DP"][1]]), lines("USB_DP")[1]]}
def dist(p, a, b):
    d = (b[0] - a[0], b[1] - a[1]); u = max(0, min(1, ((p[0] - a[0]) * d[0] + (p[1] - a[1]) * d[1]) / ((d[0] ** 2 + d[1] ** 2) or 1))); return math.dist(p, (a[0] + u * d[0], a[1] + u * d[1]))
def split(points, step=1.0):
    for a, b in zip(points, points[1:]):
        n = max(1, round(math.dist(a, b) / step))
        for i in range(n): yield math.dist(a, b) / n, (a[0] + (b[0] - a[0]) * (i + .5) / n, a[1] + (b[1] - a[1]) * (i + .5) / n)
def ohm(gap):
    g = min(max(gap, gaps[0]), gaps[-1]); i = max(k for k in range(len(gaps) - 1) if gaps[k] <= g); u = (g - gaps[i]) / (gaps[i + 1] - gaps[i])
    return [a + u * (b - a) for a, b in zip(table[gaps[i]], table[gaps[i + 1]])]
places = ["socket to protection", "protection to resistor", "resistor to via", "bottom", "via to module"]
parts, bits = [], way["N"][0][1]
near = min(range(len(bits)), key=lambda i: math.dist(bits[i], (14.65, H52 := D.H - 12)))
sections = [("F", bits[:near + 1]), ("F", bits[near:]), *way["N"][1:]]
for name, (side, points) in zip(places, sections):
    other = [(a, b) for w, q in way["P"] if w == side for a, b in zip(q, q[1:])]; todo = []
    for L, p in split(points):
        o, ps = ohm(min(dist(p, a, b) for a, b in other) - D.PAIR_WIDTH); todo.append((L, o, ps))
    parts.append((name, todo)); mm = sum(L for L, *_ in todo)
    print(f"  {name:24s} {mm:5.1f} mm, {min(o for _, o, _ in todo):3.0f} to {max(o for _, o, _ in todo):3.0f} ohm")

# ---- the circuit, one line against the middle: 45 ohm at both ends
def chain(cesd, k=1.0, cchip=5e-12):
    lumps = {0: .5e-12, 1: cesd + 1.3e-12, 2: .3e-12, 3: .4e-12, 4: .4e-12}; n, out = 0, []
    for i, (_, todo) in enumerate(parts):
        out.append(f"C{i} n{n} 0 {lumps[i]}")
        for L, o, ps in todo:                                                     # a millimetre as coil and capacitor: good far beyond what USB uses
            z = o * k / 2; T = L * ps; out += [f"L{n} n{n} n{n + 1} {T * z / 1e3:.5f}n", f"Ca{n} n{n} 0 {T / z / 2:.6f}p", f"Cb{n} n{n + 1} 0 {T / z / 2:.6f}p"]; n += 1
    for i in range(10): out += [f"Lm{i} n{n} n{n + 1} 0.2925n", f"Cn{i} n{n} 0 0.0722p", f"Cp{i} n{n + 1} 0 0.0722p"]; n += 1
    out += [f"Rm n{n} end 1m", f"Cm end 0 {cchip}"]
    return "\n".join(out)
UI = 1e12 / 480e6
random.seed(1); seq = [random.random() < .5 for _ in range(110)]
for i in range(2, len(seq) - 6, 23): seq[i:i + 6] = [True] * 6                    # bit stuffing allows six equal ones
def source(node, tr):                                                             # 17.78 mA into 45 ohm at both ends: 400 mV
    pts, v = [(0, 0)], 0
    for i, b in enumerate(seq):
        w = 1 if b else -1
        if w != v: pts += [(i * UI + 50, v), (i * UI + 50 + tr, w)]; v = w
    return f"I1 0 {node} pwl(" + " ".join(f"{t:.1f}p {x * .4 / 45 * 1.0:.6f}" for t, x in pts) + ")"
def eye(send, look, tr=625, **k):
    n = f"{source(send, tr)}\nRa n0 0 45\nRb end 0 45\n{chain(**k)}"
    t, v = run(n, f"tran 10p {len(seq) * UI / 1e3:.1f}n 0 10p", "time", f"v({look})")
    v = [2 * x for x in v]                                                         # both lines: D+ minus D-
    cross = [t[i] * 1e12 + (0 - v[i]) / (v[i + 1] - v[i]) * (t[i + 1] - t[i]) * 1e12 for i in range(len(t) - 1) if (v[i] < 0) != (v[i + 1] < 0) and t[i] > 8e-9]
    ph = [c % UI for c in cross]; mid = math.atan2(sum(math.sin(2 * math.pi * p / UI) for p in ph), sum(math.cos(2 * math.pi * p / UI) for p in ph)) / 2 / math.pi * UI
    off = [((p - mid + UI / 2) % UI) - UI / 2 for p in ph]
    inside = lambda a, b: min(abs(v[i]) for i in range(len(t)) if t[i] > 8e-9 and a <= ((t[i] * 1e12 - mid) % UI) / UI <= b)
    return (max(off) - min(off)) / UI * 100, inside(.375, .625) * 1e3, inside(.35, .65) * 1e3, max(abs(x) for x in v[len(v) // 10:]) * 1e3
print("  eye: how much the crossings wander (% of a bit, 10 allowed when sending, 30 when receiving), height from 35 to 65 % of the bit (mV), highest level (mV, 475 allowed)")
ok = True
for name, k in (("typical", dict(cesd=3.5e-12)), ("5 pF protection, 10 % low impedance", dict(cesd=5e-12, k=.9)), ("5 pF protection, 10 % high impedance", dict(cesd=5e-12, k=1.1)), ("8 pF in the module as well", dict(cesd=5e-12, k=.9, cchip=8e-12))):
    a, b = eye("end", "n0", **k), eye("n0", "end", **k)
    print(f"    {name:38s} Aria sends: {a[0]:4.1f} %, {a[2]:3.0f} mV (300 needed), {a[3]:3.0f} | Aria receives: {b[0]:4.1f} %, {b[2]:3.0f} mV (150 needed)")
    ok &= a[0] < 10 and a[2] > 300 and a[3] < 475 and b[0] < 30 and b[2] > 150
# ---- what a tester sees that sends a step with 400 ps into the socket
def tdr(**k):
    n = f"V1 s 0 pwl(0 0 1n 0 1.4n 1)\nRs s p 45\nTc p 0 n0 0 z0=45 td=1n\nRb end 0 45\n{chain(**k)}"
    t, v = run(n, "tran 5p 5n 0 5p", "time", "v(p)"); z = [(t[i], 90 * x / (1 - x)) for i, x in enumerate(v) if 3.0e-9 < t[i] < 4.9e-9]
    return [o for _, o in z], sum(b[0] - a[0] for a, b in zip(z, z[1:]) if not 70 <= a[1] <= 110) * 1e12
for name, k in (("typical", dict(cesd=3.5e-12, cchip=0)), ("worst", dict(cesd=5e-12, k=.9, cchip=0))):
    z, out = tdr(**k); print(f"  a tester's 400 ps step into the socket, {name}: {min(z):.0f} to {max(z):.0f} ohm, outside 70 to 110 for {out:.0f} ps (800 allowed)"); ok &= out < 800
print("usb: ok" if ok else "BAD: outside a template"); sys.exit(not ok)
