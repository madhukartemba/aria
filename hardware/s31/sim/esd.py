"""Static discharge into the contacts of the sockets: 4 and 8 kV from a tester's gun (IEC 61000-4-2: 150 pF, 330 ohm, first peak of 3.75 A per kV), and what is left of it at the chips.
Compared with the test every chip has passed in its factory (human body model: 100 pF, 1.5 kilohm; 2 kV for S31 and DAC, 4 kV for the ADC): peak current and charge through the pin.
Not the same pulse, so this only says where it is comfortable and where not. Assumed: the pins' own diodes with 1 ohm; resistors that do not flash over (0603 ones may, above 1 to 2 kV)."""
import sys
from spice import run
D = ".model dp d(is=1e-14 rs=1 n=1 cjo=2p)\n.model dv d(is=1e-14 rs=.5 n=1 cjo=2p)\n.model tvs d(bv={bv} ibv=1m rs={rs} n=1 is=1e-14 cjo={cj}p)\n"
PIN = "D1 {n} vd dp\nD2 0 {n} dp\nVs pw 0 3.3\nRvd pw vd .05\nVm {m} {n} 0\n"
GUN = "Ca ga 0 150p ic={v}\nRa ga gb 330\nLa gb gc 900n\nCb gd 0 12p ic={v}\nRb gd ge 230\nLb ge gc 30n\nSg gc hit ct 0 sw\nVct ct 0 pwl(0 0 1n 0 1.1n 5)\n.model sw sw(vt=2.5 vh=.1 ron=.5 roff=1e9)\nRg gc 0 1e9\nRh hit 0 1e8\n"
def shot(circuit, look="i(vm)", us=6, bv=6.5, rs=.5, cj=1.0, start=1e-9):
    t, i = run(circuit + D.format(bv=bv, rs=rs, cj=cj), f"tran .1n {us}u 0 .5n uic", "time", look)
    k0 = next(k for k, x in enumerate(t) if x > start)                             # before the shot the 3.3 V only charge the diodes
    return max(abs(x) for x in i[k0:]), sum(abs(i[k] + i[k + 1]) / 2 * (t[k + 1] - t[k]) for k in range(k0, len(t) - 1)) * 1e6
def hbm(kv): return shot(f"Ch a 0 100p ic={kv * 1e3}\nRh a b 1.5k\nLh b p 5u\n" + PIN.format(n="p1", m="p"), us=2, start=0)
two, four = hbm(2), hbm(4); print("what the factory test puts through a pin: 2 kV %.2f A, %.2f uC; 4 kV %.2f A, %.2f uC" % (*two, *four))
t, i = run(GUN.format(v=4000) + "Vm hit x 0\nRx x 0 2\n" + D.format(bv=6, rs=1, cj=1), "tran .1n .1u 0 .2n uic", "time", "i(vm)"); near = lambda ns: next(abs(a) for x, a in zip(t, i) if x > (ns + 1) * 1e-9)
print("the gun at 4 kV: first peak %.1f A (15 wanted), after 30 ns %.1f (8), after 60 ns %.1f (4)" % (max(abs(x) for x in i), near(30), near(60)))
TVS = "Da hit mid tvs\nDb 0 mid tvs\n"                                             # one that works both ways
# the USB lines: socket, 5 mm, protection chip (a diode up to its 5 V rail, a zener to ground), 22 mm to the module
USB = "L1 hit u 1.5n\nDu u r dv\nDl 0 u dv\nL2 r r2 1n\nDz 0 r2 tvs\nR5 u w {r}\nL3 w p 5n\nCp p 0 3p\n" + PIN.format(n="q", m="p")
LOUT = "R17 hit d 470\nC18 hit 0 2.2n\nCc hit 0 10p\n" + PIN.format(n="q", m="d")
LIN = "R24 hit 0 10k\nR23 hit d 10k\nR22 d 0 10k\nC29 d 0 100p\nC28 d e 10u\n" + PIN.format(n="q", m="e")
DET = "R24 hit 0 10k\nR23 hit d 10k\nR22 d 0 10k\nCx hit 0 10p\nR26 hit e 1k\n" + PIN.format(n="q", m="e")
ODET = "R17 hit dd 470\nC18 hit 0 2.2n\nDq dd vd dp\nDr 0 dd dp\nR29 hit e 4.7k\nC32 e 0 2.2u ic=0\n" + PIN.format(n="q", m="e")
CC = "R1 hit 0 5.1k\nCx hit 0 5p\nR3 hit e 10k\n" + PIN.format(n="q", m="e")
T = dict(bv=7, rs=.6, cj=1.5)                                                         # H5VSD3B: 5 V, 1.5 pF, 20 V at 25 A
rows = (("USB data into the module, 0 ohm (as built)", USB.format(r=.05), two, dict(bv=6.5, rs=1.0)), ("USB data, with 5 ohm in the resistors' places", USB.format(r=5), two, dict(bv=6.5, rs=1.0)), ("USB-C, CC pins into the module, 10 k", CC, two, {}),
        ("line-out into the DAC", LOUT + TVS, two, T), ("  the same without D32, D33", LOUT, two, {}), ("line-out, plug detection, 4.7 k + 2.2 uF", ODET, two, {}),
        ("line-in into the ADC", LIN + TVS, four, T), ("  the same without D30, D31", LIN, four, {}), ("line-in empty: plug detection into the module", DET + TVS, two, T), ("  the same without D30, D31", DET, two, {}))
print(f"  {'':52s} 4 kV: A, uC, times the factory test |  8 kV"); weak = []
for name, c, ref, k in rows:
    o = []; ratio = []
    for kv in (4, 8):
        a, q = shot(GUN.format(v=kv * 1e3) + c, **k); ratio.append(max(a / ref[0], q / ref[1])); o.append(f"{a:5.2f} {q:5.2f} {ratio[-1]:5.1f}x")
    print(f"  {name:52s} " + "    |  ".join(o) + ("" if ratio[0] < 1 else "   WEAK" if ratio[0] > 1.5 else "   close"))
v, _ = shot(GUN.format(v=8000) + LOUT + TVS, "v(hit)", bv=7, rs=.6, cj=.8); print(f"  highest voltage on C18, C19 of the line-out (50 V parts) at 8 kV: {v:.0f} V")
v, _ = shot(GUN.format(v=8000) + "C1 hit 0 7u\nCd hit xd 22u\nRd xd 0 .5\n", "v(hit)"); print(f"  5 V pins of the socket at 8 kV: the capacitors take it, +{v:.2f} V")
