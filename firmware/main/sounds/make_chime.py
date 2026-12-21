#!/usr/bin/env python3
"""Render Aria's welcome chime into chime.raw (s16le, stereo, 44.1 kHz), embedded in
the firmware. Plain Python, no dependencies.

    python3 make_chime.py               # writes chime.raw next to this script
    python3 make_chime.py preview.wav   # also writes a WAV to listen to

The sound: two low notes a fifth apart, A3 then E4 ("A" for Aria). Each is a near-pure
sine struck like a soft bar: a hint of 2nd and 3rd harmonic that fades within
~0.1 s, and a pitch that settles in the first 20 ms. A light reverb adds air.
"""
import math
import os
import struct
import sys
import wave

RATE = 44100
LEAD = 0.04      # silence first, while the DAC unmutes
LENGTH = 1.3     # seconds of sound after the lead
FADE = 0.2       # final fade to exact silence
PEAK = 10000     # about -10 dBFS; Aria's volume applies on top
WET = 0.14       # reverb level

# (Hz, start s, level, decay time constant s, attack s, pan -1..1)
NOTES = [
    (220.00, 0.00, 0.8, 0.45, 0.006, -0.15),   # A3
    (329.63, 0.17, 1.0, 0.65, 0.006, +0.15),   # E4
]

n = int(RATE * (LEAD + LENGTH))
L = [0.0] * n
R = [0.0] * n

for hz, at, amp, tau, attack, pan in NOTES:
    start = int(RATE * (LEAD + at))
    gl, gr = math.cos((pan + 1) * math.pi / 4), math.sin((pan + 1) * math.pi / 4)
    phase = 0.0
    for i in range(start, n):
        t = (i - start) / RATE
        env = (0.5 - 0.5 * math.cos(math.pi * t / attack)) if t < attack else 1.0
        env *= math.exp(-t / tau)
        if env < 1e-4 and t > attack:
            break
        phase += 2 * math.pi * hz * (1 + 0.003 * math.exp(-t / 0.02)) / RATE
        v = amp * env * (math.sin(phase)
                         + 0.10 * math.exp(-t / 0.12) * math.sin(2 * phase)
                         + 0.03 * math.exp(-t / 0.05) * math.sin(3 * phase))
        L[i] += v * gl
        R[i] += v * gr


def reverb(x, combs, allpasses, feedback=0.75, damp=0.35):
    """Freeverb-style: parallel damped combs into series all-passes."""
    out = [0.0] * len(x)
    for d in combs:
        buf, idx, low = [0.0] * d, 0, 0.0
        for i, v in enumerate(x):
            y = buf[idx]
            low = y * (1 - damp) + low * damp
            buf[idx] = v + low * feedback
            idx = (idx + 1) % d
            out[i] += y
    for d in allpasses:
        buf, idx = [0.0] * d, 0
        for i, v in enumerate(out):
            b = buf[idx]
            buf[idx] = v + b * 0.5
            out[i] = b - v
            idx = (idx + 1) % d
    return [v / len(combs) for v in out]


wl = reverb(L, [1116, 1188, 1277, 1356], [556, 441])
wr = reverb(R, [1139, 1211, 1300, 1379], [579, 464])
L = [a + WET * b for a, b in zip(L, wl)]
R = [a + WET * b for a, b in zip(R, wr)]

fade_n = int(RATE * FADE)
for i in range(n - fade_n, n):
    g = math.cos((i - (n - fade_n)) / fade_n * math.pi / 2) ** 2
    L[i] *= g
    R[i] *= g
for i in range(int(RATE * LEAD)):
    L[i] = R[i] = 0.0
peak = max(max(abs(v) for v in L), max(abs(v) for v in R))
frames = b"".join(struct.pack("<hh", round(l / peak * PEAK), round(r / peak * PEAK))
                  for l, r in zip(L, R))

here = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(here, "chime.raw"), "wb") as f:
    f.write(frames)
if len(sys.argv) > 1:
    with wave.open(sys.argv[1], "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(frames)
print(f"chime.raw: {len(frames)} bytes, {n / RATE:.2f} s")
