"""The 5 V input when a cable is plugged in, and the 3.3 V converter: start, ripple, Wi-Fi bursts, light load.
Assumed, since the data sheets do not say: the converter's inner control (peak current with a fixed off time, about 100 kHz bandwidth), the capacitors' loss with voltage
(22 uF: 30 % at 3.3 V, half at 5 V; 10 uF: 30 % at 5 V) and the cable (0.7 uH and 0.1 ohm per metre, both ways)."""
import math, sys
from multiprocessing import Pool
from spice import *

# ---- a live cable (USB-A at the other end) meets empty capacitors: coil of the cable and capacitors ring. A USB-C source switches on slowly instead.
LIMIT = 6.0                                                                       # the most U5 may ever get (U7: 6.5 V)
def plug(volt=5.0, metres=1, bounce=False, c1=10e-6, v0=7.6, tvs=False, extra=None, rf=.04, thick=False, linear=False, dt=2e-9):
    cer = lambda c, v0, v: c if linear else c / (1 + (v / v0) ** 2)                # these ceramics lose capacitance with voltage
    L, r = (.9e-6 * metres, .06 + .05 * metres + .03 + rf / 2) if thick else (.7e-6 * metres, .09 + .1 * metres + .05 + rf)                            # source and plug, cable, contacts and tracks, fuse
    il = ib = v1 = v4 = va = vx = q = top = over = peak = 0.0; vh = volt; vp = 0.0
    for n in range(int(120e-6 / dt)):
        t = n * dt; closed = not (bounce and 5e-6 < t < 30e-6)
        it = max(0.0, (v1 - 6.4) / .05) if tvs else 0.0
        ix = (v1 - vx) / extra[1] if extra else 0.0
        ic = il - ib - it - ix; vp = v1 + .004 * ic; v1 += ic / cer(c1, v0, v1) * dt
        if extra: vx += ix / extra[0] * dt
        ir = (v4 - va) / 10; v4 += (ib - ir) / cer(1e-6, 7.6, v4) * dt; va += ir / (cer(10e-6, 7.6, va) + cer(44e-6, 5, va)) * dt
        ib += (vp - v4 - .15 * ib) / .4e-6 * dt
        if closed: il += (vh - vp - r * il) / L * dt; vh += ((volt - vh) / .06 - il) / 120e-6 * dt
        else: il = 0.0
        q += il * dt; top = max(top, vp); peak = max(peak, il); over += dt * (vp > LIMIT)
    return top, peak, q * 1e6, over * 1e6
def plug_job(k): return plug(**k)
def show_plug():
    print("PLUGGING IN (highest voltage at the converter, which must stay under 6 V; current; charge: USB allows what 10 uF take, 50 uC)")
    damp = (22e-6, .5)                                                             # C38, C39 (11 uF each at 5 V) with R56, R57
    cases = [(n + (", as built" if d else ", without C38, C39"), dict(k, extra=d)) for d in (damp, None) for n, k in (("1 m cable, 5.0 V", {}), ("0.3 m cable, 5.25 V", dict(metres=.3, volt=5.25)), ("1 m cable, 5.25 V", dict(volt=5.25)),
             ("the plug bounces, 5.25 V", dict(volt=5.25, bounce=True, thick=True)), ("thick 1 m cable, 5.25 V", dict(thick=True, volt=5.25)), ("thick 2 m cable, 5.25 V", dict(thick=True, volt=5.25, metres=2)), ("thick 2 m cable, 5.5 V", dict(thick=True, volt=5.5, metres=2)))]
    cases += [("thick 2 m, 5.25 V, one capacitor missing", dict(thick=True, volt=5.25, metres=2, extra=(11e-6, 1.0)))]
    with Pool(6) as p: r = p.map(plug_job, [k for _, k in cases], 1)
    for (name, _), (v, i, q, over) in zip(cases, r): print(f"  {name:48s} {v:.2f} V{'  OVER for %.1f us' % over if over else '':20s} {i:4.1f} A {q:4.0f} uC")
    return [f"5 V input: {n}" for (n, _), x in zip(cases, r) if "without" not in n and x[3]]

# ---- the converter, step by step
def buck(load, us, ceff=30e-6, L=2.2e-6, vin=5.0, soft=False, dt=4e-9, esr=.003, fsw=1.5e6, vref=3.33, log=0):
    """load(t) in A; returns time and voltage, current in the coil, times of the pulses"""
    v = 0.0 if soft else vref; il = 0.0 if soft else load(0); on = False; end = 0; integ = il; kp = 2 * math.pi * 1e5 * 22e-6; ki = kp * 2 * math.pi * 1e4; rec = []; pulses = []
    vo = v; rh, rl = .1 + .03, .06 + .03; tmin = 60e-9; t0 = 0; imin = .3
    for n in range(int(us * 1e-6 / dt)):
        t = n * dt; r = vref * min(1, t / 8e-4) if soft else vref; e = r - vo; want = integ + kp * e
        if 0 < want < 3: integ += ki * e * dt
        if on:
            il += (vin - vo - il * rh) / L * dt
            if (il >= min(3.0, max(imin, want + .17)) and t - t0 >= tmin): on = False; end = t + (1 - vref / vin) / fsw
        else:
            il -= (vo + il * rl) / L * dt
            if il < 0: il = 0.0
            if t >= end and (il > 0 and want > il or vo < r): on = True; t0 = t; pulses.append(t)
        ic = il - load(t); v += ic / ceff * dt; vo = max(0, v + ic * esr)
        if n % 10 == 0: rec.append((t, vo, il))
    return rec, pulses
def job(a):
    name, k = a
    if name == "start":
        r, _ = buck(lambda t: .1 if t > 8e-4 else 0, 1300, soft=True, **k); return max(i for *_, i in r), max(v for _, v, _ in r), next(t for t, v, _ in r if v > 3.0)
    if name == "step":
        lo, hi, kk = k; r, _ = buck(lambda t: hi if 1.5e-4 < t < 4e-4 else lo, 650, **kk); b = [v for t, v, _ in r if t > 1.0e-4]; return min(b), max(b)
    I, kk = k; r, p = buck(lambda t: I, 1500, **kk); late = [(t, v) for t, v, _ in r if t > 7e-4]; n = [t for t in p if t > 7e-4]
    return max(v for _, v in late) - min(v for _, v in late), len(n) / 8e-4
VREF = [(.6 * (1 + s * .02)) * (1 + 100 / 22 * (1 + s * .01) / (1 - s * .01)) for s in (-1, 0, 1)]
def main():
    bad = show_plug()
    print(f"CONVERTER: set to {VREF[1]:.2f} V, {VREF[0]:.2f} to {VREF[2]:.2f} with every tolerance; the module wants 3.0 to 3.6")
    caps = dict(expected=30e-6, half=20e-6); loads = (.005, .02, .06, .15, .4, .8); steps = ((.08, .45), (.05, .70))
    jobs = [("start", dict(ceff=c)) for c in caps.values()] + [("step", (a, b, dict(ceff=c))) for c in caps.values() for a, b in steps] + [("ripple", (i, {})) for i in loads]
    with Pool(6) as p: r = p.map(job, jobs, 1)
    for n, (i, v, t) in zip(caps, r): print(f"  start, capacitors {n:9s}: coil up to {i:.2f} A (3 allowed), highest {v:.2f} V, over 3.0 V after {t * 1e3:.2f} ms")
    r = r[2:]
    for n, c in caps.items():
        for a, b in steps:
            lo, hi = r.pop(0); w = lo - 3.33 + VREF[0]; print(f"  current from {a * 1e3:.0f} to {b * 1e3:.0f} mA and back, capacitors {n:9s}: {lo:.2f} to {hi:.2f} V; {w:.2f} at the lowest setting (3.0 needed)")
            if w < 3.0 or hi - 3.33 + VREF[2] > 3.6: bad.append("3.3 V outside the module's limits")
    for i, (pp, f) in zip(loads, r): print(f"  steady {i * 1e3:4.0f} mA: ripple {pp * 1e3:4.1f} mV, {f / 1e3:5.0f} thousand pulses a second" + ("  <- audible range" if f < 2e4 else ""))
    # its second harmonic lies next to 3.072 MHz, where the ADC samples: what of it arrives at its supply pin
    n = """I1 p 0 dc 0 ac 1
Ls p s .7u
Rs s 0 .2
C1 p c1 7u
L1 c1 c1r 1n
R1 c1r 0 .004
Lb p b .4u
Rb b q 7
C4 q c4 .7u
L4 c4 0 .8n
R20 q adc 10
C5 adc c5 27u
L5 c5 c5r .4n
R5 c5r 0 .003
Radc adc 0 580"""
    f, a, p5 = run(n, "ac lin 1 3.072meg 3.072meg", "frequency", "v(adc)", "v(p)"); i2 = .3 / math.pi * abs(math.sin(2 * math.pi * VREF[1] / 5)) / 2 ** .5
    print(f"  second harmonic at 300 mA: {abs(p5[0]) * i2 * 1e3:.1f} mV on 5 V, {abs(a[0]) * i2 * 1e6:.2f} uV at the ADC's supply ({20 * math.log10(abs(a[0]) * i2 / 1.0607):.0f} dBFS before the ADC suppresses any)")
    print("\n".join("BAD: " + b for b in bad) or "5 V input and converter: ok"); return bool(bad)
if __name__ == "__main__": sys.exit(main())
