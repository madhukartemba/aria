"""Do the small circuits still work when every part is at the edge of its tolerance? 20000 random boards, evenly spread over the tolerances.
Limits from the ESP32-S31's data sheet: low below 0.25, high above 0.75 of the supply, pull-up 45 k (only a typical value: 25 to 80 k assumed). The ADC ends at about 2 V."""
import math, random, sys
random.seed(1); N = 20000; bad = []
r = lambda v, t=.01: v * random.uniform(1 - t, 1 + t)
vdd = lambda: r(.6, .02) * (1 + r(100) / r(22))
def spread(f): v = sorted(f() for _ in range(N)); return v[0], v[N // 2], v[-1]
def say(name, f, lo=None, hi=None, unit="V", d=2):
    a, m, b = spread(f); ok = (lo is None or a >= lo) and (hi is None or b <= hi)
    print(f"  {name:62s} {a:.{d}f} / {m:.{d}f} / {b:.{d}f} {unit:4s}" + ("" if lo is None else f" from {lo} ") + ("" if hi is None else f" up to {hi} ") + ("allowed" if lo is not None or hi is not None else "") + ("" if ok else "   BAD"))
    if not ok: bad.append(name)
print("lowest / middle / highest")
say("3.3 V supply", vdd, 3.0, 3.6)
say("voltage of the 5 V sense line at 5.5 V", lambda: 5.5 * (a := r(10)) / (a + r(22)), hi=2.0)
rd = lambda: r(5.1)
for amps, ua, tol, lo, hi in (("0.5 A", 80, .20, .25, .61), ("1.5 A", 180, .08, .70, 1.16), ("3 A", 330, .08, 1.31, 2.04)):
    say(f"CC line, charger for {amps}, as a current", lambda: ua * r(1, tol) * rd() / 1e3, lo, min(hi, 2.0))
for amps, k, tol, lo, hi in (("0.5 A", 56, .20, .25, .61), ("1.5 A", 22, .05, .70, 1.16), ("3 A", 10, .05, 1.31, 2.04)):
    say(f"CC line, charger for {amps}, as a resistor to 5 V", lambda: random.uniform(4.75, 5.5) * (a := rd()) / (a + r(k, tol)), lo, min(hi, 2.0))
pull = lambda: random.uniform(25, 80)
def line(): a = 1 / (1 / r(10) + 1 / (r(10) + r(10))) + r(1); return a / (a + pull())
say("line-in socket empty: detection, as a part of the supply", line, hi=.25, unit="")
def out(): a = r(.47) + r(4.7); return a / (a + pull())
say("line-out socket empty: detection without music", out, hi=.25, unit="")
def swing(f): return lambda: 2.1 * 2 ** .5 / math.hypot(1, 2 * math.pi * f * r(4.7e3) * 2.2e-6 * random.uniform(.6, 1.1))
for f in (20, 50, 100): say(f"  full-scale {f} Hz music on that line, up and down by", swing(f))
print("    -> below 0 V only through 4.7 k (0.6 mA at most): harmless. But the pin can read high for part of a bass wave: the firmware must see it high for 200 ms without a break")
say("time until EN lets the chip start", lambda: r(10e3) * 1e-6 * random.uniform(.6, 1.1) * math.log(1 / (1 - .75)) * 1e3, lo=2.0, unit="ms", d=1)
say("rise of the I2C lines (400 kHz)", lambda: .8473 * r(4.7e3) * random.uniform(35, 60) * 1e-12 * 1e9, hi=300, unit="ns", d=0)
def light(v20, i20, ohm, n=1.9):                                                  # a diode with its voltage at a known current
    v0, i = vdd() - .02, 1e-3; vf = random.uniform(*v20)
    lo, hi = 0.0, .02
    for _ in range(40):
        i = (lo + hi) / 2; drop = vf + n * .02585 * math.log(i / i20) - 12 * (i20 - i) if i else 0
        lo, hi = (i, hi) if v0 - drop - i * r(ohm, .0) - 40 * i > 0 else (lo, i)
    return i * 1e3
say("current of a red light", lambda: light((1.8, 2.4), .02, 470), lo=.5, hi=20, unit="mA")
say("current of the optical output's LED", lambda: light((1.8, 2.4), .02, 100), lo=5, hi=20, unit="mA")
say("current of a green or blue light", lambda: light((2.8, 3.4), .02, 470), lo=.2, hi=20, unit="mA")
print("\n".join("BAD: " + b for b in bad) or "tolerances: ok"); sys.exit(bool(bad))
