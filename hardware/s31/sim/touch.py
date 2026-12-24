"""A finger on the lid: what it adds to each touch spring, against what the wires beside its line can do. touch.py [board]
The finger comes from a 3D field (touch.c), the wires from crosstalk.py. Not known: what the module and the chip's pin add (PIN), so the percentages are rough."""
import contextlib, io, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)) + "/"
PIN = 5.0            # pF in the module and the chip, assumed
NEED = 1.5           # % that ESP-IDF's touch example takes as a touch
GOOD = 3.0           # % that Espressif's touch design guide asks for
with contextlib.redirect_stdout(io.StringIO()): from crosstalk import G, Ln, b
spots = {f.GetReference(): (f.GetPosition().x / 1e6, f.GetPosition().y / 1e6) for f in b.GetFootprints() if "TOUCH_SPRING" in f.GetFPIDAsString()}
assert [spots[f"SW{i}"] for i in range(3, 9)] == [(14.5, 31.8), (25.5, 31.8), (36.5, 31.8), (47.5, 31.8), (31, 21.8), (31, 38.6)], "springs moved: change S in touch.c"
WASHER = "disc=7 hole=3.2 slot=7.6"
CASES = [("finger, 9 mm wide", "", "finger=9"), ("small finger, 6 mm", "", "finger=6"), ("finger on the next spring", "", "finger=9 fx=36.5"),
         ("spring 0.05 mm off its pad", "gap=.05", "finger=9"), ("7 mm washer (M3) on the spring", WASHER, "finger=9"), ("the same, small finger", WASHER, "finger=6")]
def field(a): return float(subprocess.run([HERE + "../out/sim/touch", "room=14", *a.split()], capture_output=True, text=True, check=True).stdout.split()[0])
jobs = sorted({c for _, c, _ in CASES} | {f"{c} {f}" for _, c, f in CASES})
with ThreadPoolExecutor(4) as ex: own = dict(zip(jobs, ex.map(field, jobs)))
adds = {n: own[f"{c} {f}"] - own[c] for n, c, f in CASES}
for n, d in adds.items(): print(f"{n}: {d:.3f} pF")
bad = 0; finger, washer = adds[CASES[0][0]], adds[CASES[4][0]]
for i in range(1, 7):
    t = f"TOUCH{i}"; near = sorted(((c, a) for (n, a), c in G.items() if n == t and not a.startswith("TOUCH") and "nconnected" not in a), reverse=True)
    total = Ln[t] * .0972 + own[""] + PIN      # 97.2 pF/m: a lone track in tracks.txt
    others = sum(c for c, _ in near); low = finger / total * 100 < NEED or others > finger / 4; bad |= low
    print(f"{t}: {total:.1f} pF in all, finger {finger / total * 100:.1f} % (with washer {washer / total * 100:.1f} %; {NEED} needed, {GOOD} good); all other wires together {others / finger * 100:.0f} % of a finger, most from {near[0][1]} {near[0][0] / finger * 100:.0f} %" + (" BAD" if low else ""))
sys.exit(bad)
