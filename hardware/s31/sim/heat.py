"""How warm the board gets: a sheet of copper and glass fibre, 1 mm squares, cooled by the air on both sides. heat.py [board]
Assumed: 10 W/m2K on each side lying open, 5 in a closed plastic case (the air inside is warmer than the room); copper covers 85 % of each layer."""
import math, os, sys
import pcbnew
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)) + "/..")
import design as D
b = pcbnew.LoadBoard(sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__)) + "/../aria-s31.kicad_pcb")
W, H = int(D.W), int(D.H); KT = 390 * 105e-6 * .85 + .3 * 1.5e-3                                # W/K along the board: 2 x 35 and 2 x 17.5 um of copper
at = lambda ref: (lambda p: (p.x / 1e6, p.y / 1e6))(b.FindFootprintByReference(ref).GetPosition())
def losses(ma33, ma5):
    """watts per part, for a current (mA) of the module and one of the audio chips"""
    i = ma33 / 1e3 + .035; conv = i * i * .08 + i * i * .06 + 5 * i * 6e-9 * 1.5e6 * 1.5 + .012     # both switches and coil, switching, gates
    total = 3.33 * i + conv + 5 * ma5 / 1e3
    return {"U1": 3.33 * ma33 / 1e3, "U5": conv - i * i * .06, "L1": i * i * .06, "U7": 1.67 * .024, "U4": 3.3 * .024, "U3": .062, "DS1": .06, "F1": .05 * (total / 5) ** 2}, total
def field(P, h, steps=4000):
    cell = (1e-3) ** 2; q = [[0.0] * W for _ in range(H)]; size = {"U1": (18, 18), "DS1": (10, 4)}
    for ref, p in P.items():
        x, y = at(ref); w, l = size.get(ref, (4, 4)); spots = [(i, j) for j in range(H) for i in range(W) if abs(i + .5 - x) <= w / 2 and abs(j + .5 - y) <= l / 2]
        for i, j in spots: q[j][i] += p / len(spots)
    avg = sum(P.values()) / (2 * h * W * H * cell); T = [[avg] * W for _ in range(H)]; g = 2 * h * cell; om = 1.9
    for n in range(steps):
        worst = 0
        for j in range(H):
            row = T[j]; up = T[j - 1] if j else None; dn = T[j + 1] if j < H - 1 else None; qj = q[j]
            for i in range(W):
                s = 0.0; k = 0
                if i: s += row[i - 1]; k += 1
                if i < W - 1: s += row[i + 1]; k += 1
                if up: s += up[i]; k += 1
                if dn: s += dn[i]; k += 1
                d = (KT * s + qj[i]) / (KT * k + g) - row[i]; row[i] += om * d; worst = max(worst, abs(d))
        if worst < 1e-4: break
    return T
bad = []
for name, ma, h in (("playing, open", 150, 10), ("playing, closed case", 150, 5), ("sending without a pause, closed case", 375, 5)):
    P, total = losses(ma, 13); T = field(P, h); near = lambda r: T[min(H - 1, int(at(r)[1]))][min(W - 1, int(at(r)[0]))]
    chip = near("U5") + 41 * P["U5"]; print(f"{name}: {total:.2f} W, {total / 5 * 1e3:.0f} mA at 5 V. Warmer than the air around it: board {min(map(min, T)):.0f} to {max(map(max, T)):.0f} K, module {near('U1'):.0f}, converter {chip:.0f}, DAC {near('U4') + 40 * P['U4']:.0f}, ADC {near('U3') + 40 * P['U3']:.0f}, microphone {near('U9'):.0f}")
    room = min(85 - near("U1"), 125 - chip); print(f"    the module may have 85 C around it, the converter 125 inside: fine in a room up to {room:.0f} C")
    if room < (50 if ma < 300 else 30): bad.append(f"{name}: too warm")
rise = lambda amps, mm: (amps / (.048 * (mm / .0254 * 35 / 25.4) ** .725)) ** (1 / .44)   # IPC-2221, outer layers
for n, a, mm in (("5 V, 0.6 mm wide", 1.0, .6), ("quiet 5 V, 0.3 mm wide", .1, .3)): print(f"track for {n}, at {a} A: {rise(a, mm):.1f} K warmer than the board")
print("\n".join("BAD: " + x for x in bad) or "heat: ok"); sys.exit(bool(bad))
