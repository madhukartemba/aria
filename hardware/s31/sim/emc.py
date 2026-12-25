"""Radio noise of the board, estimated from its real tracks: does anything come near the limit for homes (CISPR 32 class B: 40 dBuV/m at 3 m up to 230 MHz, 47 above)?
Not a compliance test, which needs a lab and a real board; it says where to look first. The module's own radio is not in it. emc.py [board]
Three ways out: loops radiate by themselves; the voltage along the ground plane drives the cables like an antenna; noise on the 5 V leaves through the USB cable.
On the safe side: cables as long as is worst for every frequency, everything adds up along the whole track, 4 dB from the floor's reflection.
Assumed: edges of 1 ns (clocks) and 2 ns (converter), 20 ohm in the S31's pins, 5 pF per input, the converter's ringing (250 MHz, 0.3 A, five swings)."""
import cmath, math, os, sys
from collections import defaultdict
import pcbnew
from spice import run
b = pcbnew.LoadBoard(sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__)) + "/../aria-s31.kicad_pcb")
MU = 4e-7 * math.pi; W = 62e-3
limit = lambda f: 40 if f < 230e6 else 47
dbu = lambda v: 20 * math.log10(max(v, 1e-12) / 1e-6)

def plane(h, x0):
    """H/m of a plane W wide under a track at height h, x0 from its middle: the current in the plane spreads until the plane is at one potential."""
    edges = {-W / 2, W / 2}; s = h / 4
    while s < W:
        edges |= {x for x in (x0 - s, x0 + s) if abs(x) < W / 2}; s *= 1.12
    for k in range(1, 40): edges |= {-W / 2 * math.cos(math.pi * k / 40)}           # finer towards the edges, where current crowds
    e = sorted(edges); strips = [((a + c) / 2, c - a) for a, c in zip(e, e[1:]) if c - a > 1e-8]; n = len(strips)
    A = [[-2e-7 * math.log(abs(x - y) if i != j else .2231 * w) for j, (y, w) in enumerate(strips)] + [-1.0, 2e-7 * math.log(math.hypot(x - x0, h))] for i, (x, _) in enumerate(strips)]
    A.append([1.0] * n + [0.0, -1.0])                                              # what goes out comes back; the last unknown is the plane's potential
    for i in range(n + 1):
        p = max(range(i, n + 1), key=lambda r: abs(A[r][i])); A[i], A[p] = A[p], A[i]
        for r in range(i + 1, n + 1):
            if f := A[r][i] / A[i][i]: A[r] = [u - f * v for u, v in zip(A[r], A[i])]
    x = [0.0] * (n + 1)
    for i in range(n, -1, -1): x[i] = (A[i][-1] - sum(A[i][k] * x[k] for k in range(i + 1, n + 1))) / A[i][i]
    return abs(x[n])
H1 = .21e-3 + .0175e-3
LP = {"middle": plane(H1, 0), "edge": plane(H1, W / 2 - 4e-3)}
print("ground plane under a track 0.21 mm above it: %.2f nH/m in the middle, %.2f near the edge (the track itself: about 300)" % (LP["middle"] * 1e9, LP["edge"] * 1e9))

length = defaultdict(lambda: [0.0, 0.0, 0])
for t in b.GetTracks():
    n = t.GetNetname().lstrip("/")
    if t.GetClass() == "PCB_VIA": length[n][2] += 1
    else: length[n][0 if t.GetLayer() == pcbnew.F_Cu else 1] += t.GetLength() / 1e9
def trapezoid(f, f0, amp, duty, tr):                                               # rms of the harmonic at f
    n = round(f / f0); s = lambda x: 1 if x == 0 else math.sin(x) / x
    return 2 * amp * duty * max(abs(s(math.pi * n * duty)), 1 / (math.pi * n * duty) * .7) * abs(s(math.pi * f * tr)) / 2 ** .5     # odd and even ones alike: a real duty is never exact
def far(volts, f, r=3): return 60 * volts / 73 / r * 1.6                          # a resonant antenna of cables, driven in the middle
bypass = [f.GetReference() for f in b.GetFootprints() if f.GetReference().startswith("C") and {p.GetNetname() for p in f.Pads()} == {"/+3V3", "/GND"}]
AREA = {b.GetLayerName(l): z.GetFilledPolysList(l).Area() / 1e18 for z in b.Zones() if not z.GetIsRuleArea() for l in z.GetLayerSet().Seq()}
CP = 4.4 * 8.854e-12 * (min(AREA["In1.Cu"], AREA["In2.Cu"]) / 1.065e-3 + AREA["B.Cu"] / .21e-3)
def between(f):
    """ohm between the 3.3 V plane and ground on both sides of it: their capacitance, the glass fibre's losses and the capacitors (1.8 nH each with their vias)"""
    w = 2 * math.pi * f; y = 1j * w * CP * (1 - .02j) + len(bypass) / (.03 + 1j * w * 1.8e-9); return abs(1 / y)
def field(I, f, long, area, bottom, vias):
    """V/m at 3 m: the loop itself, the plane's voltage, and for tracks on the underside the jump of the return current from the 3.3 V plane to ground"""
    w = 2 * math.pi * f; loop = 1.316e-14 * f * f * area * I / 3 * 1.6
    cables = far(w * LP["edge"] * long * I, f)
    jump = I * (between(f) + .1 * w * 1.8e-9) * (vias > 0) * 2;      # beside the via, a tenth of the plane, the voltage is higher
    patch = 1e-7 * w * w * 8.854e-12 * jump * (AREA["In2.Cu"] - AREA["B.Cu"]) / 3 * 1.6      # above and below cancel where both sides have ground
    return loop, cables, patch
def harmonics(f0): return [n * f0 for n in range(math.ceil(30e6 / f0), int(1e9 / f0) + 1)]
worst = {}
def note(name, parts):
    """parts: [(f, field)]"""
    f, e, *how = max(parts, key=lambda p: dbu(p[1]) - limit(p[0])); worst[name] = limit(f) - dbu(e)
    print(f"  {name:58s} {dbu(e):5.0f} dBuV/m at {f / 1e6:4.0f} MHz: {limit(f) - dbu(e):4.0f} dB below the limit" + (" (loop %.0f, cables %.0f, planes %.0f)" % tuple(dbu(x) for x in how[0]) if how else "") + ("   LOOK HERE" if limit(f) - dbu(e) < 6 else ""))
print(f"{len(bypass)} capacitors between the 3.3 V plane and ground, {CP * 1e12:.0f} pF of the planes themselves; {AREA['B.Cu'] / AREA['In2.Cu'] * 100:.0f} % of that plane has ground on both sides")
print("CLOCKS AND DATA (3.3 V swing)")
for name, nets, f0, inputs in (("MCLK, 12.3 MHz", ("MCLK_MCU", "MCLK"), 12.288e6, 1), ("BCK, 3.1 MHz", ("BCK_MCU", "BCK"), 3.072e6, 2), ("BCK at 96 kHz, 6.1 MHz", ("BCK_MCU", "BCK"), 6.144e6, 2), ("microphone clock, 3.1 MHz", ("MIC_CLK_MCU", "MIC_CLK"), 3.072e6, 1),
                               ("data to the DAC", ("DIN_MCU", "DAC_DIN"), 1.536e6, 1), ("data from the ADC", ("ADC_DOUT", "ADC_OUT"), 1.536e6, 1), ("data of the microphone (no resistor)", ("MIC_DATA",), 1.536e6, 1),
                               ("optical output, 48 kHz", ("OPTICAL", "OPTICAL_K"), 3.072e6, 0), ("optical output, 96 kHz", ("OPTICAL", "OPTICAL_K"), 6.144e6, 0)):
    top, bot, vias = (sum(length[n][k] for n in nets) for k in range(3)); c = (top + bot) * 100e-12 + 5e-12 * inputs + 1e-12; r = 20 + (33 if len(nets) > 1 else 0); out = []
    led = nets[0] == "OPTICAL"; r = 120 if led else r                               # 100 ohm; the LED counts as a short circuit to 3.3 V, the worst it can be
    for f in harmonics(f0):
        I = trapezoid(f, f0, 3.3, .5, 1e-9) / abs(r + (0 if led else 1 / (2j * math.pi * f * c))); parts = field(I, f, top + bot, (top + bot) * .21e-3, bot, vias); out.append((f, math.sqrt(sum(e * e for e in parts)), parts))
    note(f"{name} ({(top + bot) * 1e3:.0f} mm)", out)

print("CONVERTER, 1.5 MHz, 0.4 A")
FS, IL = 1.5e6, .4
def hot(f):                                                                        # what it draws from its input capacitors: steps, and ringing after each
    ring = lambda f: abs(FS * .3 * 2 * math.pi * 250e6 / ((math.pi * 250e6 / 5 + 2j * math.pi * f) ** 2 + (2 * math.pi * 250e6) ** 2)) * 2 / 2 ** .5
    return trapezoid(f, FS, IL, .67, 2e-9) + ring(f)
note("its input loop and the ground under it", [(f, math.sqrt(sum(e * e for e in field(hot(f), f, 6e-3, 3e-6, 0, 0)))) for f in harmonics(FS)])
# the switching node and the coil on it: a little of their charge sees the cables instead of the plane, about 2/pi x height / radius of the board
def coil(f): return 2 * math.pi * f * .4e-12 * 2 / math.pi * 1.5e-3 / 35e-3 * trapezoid(f, FS, 5, .67, 2e-9) * 1.2
note("the coil's body as an antenna", [(f, 60 * coil(f) / 3 * 1.6) for f in harmonics(FS)])

# ---- 5 V: what of the converter's pulses gets as far as the USB socket. Coils in nH: 0.25 per mm of 0.6 mm track, 1.8 for a change of layer, 1 to 1.7 in and at a capacitor
def supply(extra=""):
    return f"""I1 u 0 dc 0 ac 1
L1 u c2 .5n
C2 c2 x2 80n
L2 x2 y2 1.1n
R2 y2 0 .02
L3 c2 c1 .6n
C1 c1 x1 7u
L4 x1 y1 1.7n
R1 y1 0 .005
L5 c1 fb 5.5n
Cd fb xd 22u
Ld xd yd 1n
Rd yd 0 .5
Rf fb fg .04
Lf fg v 2n
Cv v 0 30p
L6 v j 7n
Rcable j 0 100
{extra}
"""
def out5(extra=""):
    f, v = run(supply(extra), "ac dec 200 30meg 1g", "frequency", "v(j)"); f = [abs(x) for x in f]; v = [abs(x) for x in v]
    def z(x): i = min(len(f) - 2, max(0, int(math.log10(x / 30e6) * 200))); return v[i]
    return [(x, z(x) * hot(x)) for x in harmonics(FS)]
built = "Cs j xs 80n\nLs xs ys 1.7n\nRs ys 0 .02\n"                                   # C40, 2.5 mm from the socket's contact
plain = out5(built); f, v = max(plain, key=lambda p: dbu(p[1]) - limit(p[0])); print(f"  noise on the 5 V at the USB socket: {v * 1e3:.1f} mV at {f / 1e6:.0f} MHz")
def cable(parts, shield): return [(f, far(.5 * v * shield, f)) for f, v in parts]      # half of it is common to all wires: in the cable both are alike, on the board not
note("5 V through a USB cable without shield", cable(plain, 1)); note("  the same without C40", cable(out5(), 1)); note("5 V through a USB cable with shield (30 dB)", cable(plain, 10 ** (-30 / 20)))
