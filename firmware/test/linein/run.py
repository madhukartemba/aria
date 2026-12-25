#!/usr/bin/env python3
"""How much noise does Wi-Fi leave in the line-in? Needs an S3 board with Aria's firmware and a PCM1808 module.

Wiring: "PCM1808 ADC" in docs/wiring.md, with LIN and RIN both joined to the module's GND. Then, in this folder:

    . ~/esp/esp-idf/export.sh && idf.py build
    ./run.py aria.local                    # test program in, four recordings, results, Aria back
    ./run.py --self-test                   # the sums, on made-up recordings

The test program goes in like any update. It leaves Aria's own program and settings alone, and every restart, also by
pulling the plug, brings Aria back. Plain Python.
"""
import argparse, array, cmath, json, math, os, random, socket, sys, threading, time, urllib.error, urllib.request, wave

SINK, SOURCE = 7779, 7780                  # ports in main/linein_test.c
N = 8192                                   # of the Fourier transform: 5.9 Hz per line
# What counts as good: noise below that of a CD (16 bits: about -93 dB), no tone or tick that sticks out
MAX_NOISE, MAX_TONE, MAX_TICK = -90, -95, -80
MODES = (("off", "Wi-Fi off"), ("idle", "Wi-Fi on, idle"), ("receive", "receiving"), ("send", "sending"))


# ---- sums. 0 dB is the loudest sine that fits ----

def fft(x):
    n = len(x)
    if n == 1:
        return x
    a, b = fft(x[::2]), fft(x[1::2])
    t = [w * v for w, v in zip(TWIDDLE[n], b)]
    return [p + q for p, q in zip(a, t)] + [p - q for p, q in zip(a, t)]


TWIDDLE = {1 << k: [cmath.exp(-2j * math.pi * i / (1 << k)) for i in range(1 << k >> 1)] for k in range(1, 14)}


def a_weight(f):
    """The ear's sensitivity to quiet sound, as a factor for the power"""
    g = f * f
    r = 12194 ** 2 * g * g / ((g + 20.6 ** 2) * math.sqrt((g + 107.7 ** 2) * (g + 737.9 ** 2)) * (g + 12194 ** 2))
    return (r * 1.2589) ** 2


def db(power):
    return 10 * math.log10(power + 1e-20)


def analyse(raw, rate):
    """raw: 32-bit left and right, as recorded. One dictionary for each channel."""
    pcm = array.array("i", raw[:len(raw) // 8 * 8])
    if sys.byteorder == "big":
        pcm.byteswap()
    both = [pcm[0::2], pcm[1::2]]
    window = [.5 - .5 * math.cos(2 * math.pi * i / N) for i in range(N)]
    power = [[0.] * (N // 2) for _ in both]
    frames = len(both[0]) // N
    for k in range(frames):                # both channels in one transform, as real and imaginary part
        l, r = (c[k * N:(k + 1) * N] for c in both)
        ml, mr = sum(l) / N, sum(r) / N
        x = fft([complex((p - ml) * w, (q - mr) * w) for p, q, w in zip(l, r, window)])
        for i in range(1, N // 2):
            u, v = x[i], x[N - i].conjugate()
            power[0][i] += abs(u + v) ** 2 / 4
            power[1][i] += abs(u - v) ** 2 / 4
    out = []
    lines = range(math.ceil(20 * N / rate), min(int(20000 * N / rate), N // 2 - 1))
    for c, p in zip(both, power):
        full = frames * (2 ** 31 * N / 4) ** 2           # what a full sine leaves in its line (this window halves it)
        p = [v / full for v in p]
        # The window spreads a sine over 1.5 lines
        noise = sum(p[i] for i in lines) / 1.5
        weighted = sum(p[i] * a_weight(i * rate / N) for i in lines) / 1.5
        top = max(lines, key=lambda i: p[i])
        # Ticks: loudness of every 5 ms, without what is below about 200 Hz
        step, k, low, blocks = rate // 200, 1 - math.exp(-2 * math.pi * 200 / rate), c[0], []
        for at in range(0, len(c) - step + 1, step):
            e = 0
            for v in c[at:at + step]:
                low += k * (v - low)
                e += (v - low) ** 2
            blocks.append(e / step * 2 / 2 ** 62)
        blocks = sorted(blocks[20:])                     # the filter needs a moment
        out.append({"different": len(set(c)), "offset": sum(c) / len(c) / 2 ** 31, "noise": db(noise), "a": db(weighted),
                    "tone": db(p[top]), "tone_hz": top * rate / N, "tick": db(blocks[-1]), "usual": db(blocks[len(blocks) // 2])})
    return out


def table(results):
    print(f"\n{'':16}{'':7}{'noise':>8}{'as heard':>10}{'loudest tone':>22}{'loudest 5 ms (usual)':>24}")
    for key, name in MODES:
        for side, r in zip(("left", "right"), results.get(key, ())):
            print(f"{name if side == 'left' else '':16}{side:7}{r['noise']:8.1f}{r['a']:10.1f}"
                  f"{r['tone']:12.1f} at {r['tone_hz']:5.0f}{r['tick']:14.1f} ({r['usual']:.1f})")
    print("in dB below the loudest sine; \"as heard\": A-weighted")


def verdict(results):
    """(good?, sentence)"""
    every = [r for rs in results.values() for r in rs]
    if any(r["different"] < 16 for r in every):
        return False, "No sound data: the ADC does not answer. Check 5 V, 3.3 V, GND and the wires on 18, 4, 5 and 39."
    if any(abs(r["offset"]) > .5 or r["noise"] > -50 for r in every):
        return False, "Far too loud for silence: check that LIN and RIN go to the module's GND, and FMT, MD0 and MD1 as well."
    worst = {k: max(r["a"] for r in rs) for k, rs in results.items()}
    bad = [name for k, name in MODES if k in results and any(
        r["a"] > MAX_NOISE or r["tone"] > MAX_TONE or r["tick"] > MAX_TICK for r in results[k])]
    rise = max(worst.values()) - worst["off"] if "off" in worst else 0
    if not bad:
        return True, f"Good: quieter than a CD's own noise all the time. Wi-Fi adds {max(rise, 0):.1f} dB at most."
    if MODES[0][1] in bad:
        return False, f"Too much noise even with Wi-Fi off, so that part is not Wi-Fi's (supply or wiring). Wi-Fi adds {max(rise, 0):.1f} dB."
    return False, f"Wi-Fi gets into the line-in ({', '.join(bad)}): {rise:.1f} dB more noise than with Wi-Fi off."


# ---- the speaker ----

def ask(host, path, data=None, timeout=10):
    with urllib.request.urlopen(urllib.request.Request(f"http://{host}{path}", data=data), timeout=timeout) as r:
        return r.read()


def wait(host, good, what, secs):
    end = time.time() + secs
    while time.time() < end:
        try:
            s = json.loads(ask(host, "/state", timeout=2))
            if good(s):
                return s
        except (OSError, ValueError):
            pass
        time.sleep(.5)
    raise SystemExit(f"{what}: no answer within {secs} s. Pull the plug and put it back: Aria's own program starts again.")


def traffic(host, port, stop):
    """Keeps the connection busy until told to stop"""
    with socket.create_connection((host, port), 5) as s:
        block = bytes(65536)
        while not stop.is_set():
            try:
                if port == SINK:
                    s.sendall(block)
                elif not s.recv(65536):
                    return
            except OSError:
                return


def record(host, mode, secs):
    stop, t = threading.Event(), None
    if mode in ("receive", "send"):
        t = threading.Thread(target=traffic, args=(host, SINK if mode == "receive" else SOURCE, stop), daemon=True)
        t.start()
    ask(host, f"/record?secs={secs}&off={int(mode == 'off')}", b"")
    time.sleep(secs + 2)
    s = wait(host, lambda s: not s["busy"], mode, 60)
    stop.set()
    if t:
        t.join(6)
    raw = ask(host, "/data", timeout=60)
    if len(raw) != secs * s["rate"] * 8:
        raise SystemExit(f"{mode}: the recording is incomplete ({len(raw)} bytes)")
    if s["overflows"]:
        print(f"  {mode}: {s['overflows']} gaps in the recording, which look like ticks", file=sys.stderr)
    moved = {"receive": s["received"], "send": s["sent"]}.get(mode)
    if moved is not None:
        print(f"  {mode}: {moved * 8 / secs / 1e6:.0f} Mbit/s, signal {s['rssi']} dBm")
        if moved * 8 / secs < 2e6:
            print("  that is too little to count as busy")
    return raw, s["rate"]


def save(folder, mode, raw, rate):
    """24-bit WAV, and one 60 dB louder to listen to"""
    pcm = array.array("i", raw)
    for name, gain in ((mode, 1), (mode + "-60dB-louder", 1000)):
        mean = [sum(pcm[c::2]) / (len(pcm) // 2) if gain > 1 else 0 for c in (0, 1)]
        data = b"".join(int(max(-2 ** 31, min(2 ** 31 - 1, (v - mean[i & 1]) * gain))).to_bytes(4, "little", signed=True)[1:]
                        for i, v in enumerate(pcm))
        with wave.open(os.path.join(folder, name + ".wav"), "wb") as w:
            w.setparams((2, 3, rate, 0, "NONE", ""))
            w.writeframes(data)


def install(host, image):
    try:
        if json.loads(ask(host, "/status")).get("source"):
            raise SystemExit("Aria is playing: stop the music first")
    except urllib.error.HTTPError:
        return print("the test program is running already")
    with open(image, "rb") as f:
        print("sending the test program ...")
        ask(host, "/ota", f.read(), 120)


def self_test():
    rate, secs = 48000, 4
    rnd = random.Random(1)

    def make(level, tone=None, ticks=None, extra=lambda i: 0):
        s = 10 ** (level / 20) / math.sqrt(2) * 2 ** 31
        a, f = (10 ** (tone[0] / 20) * 2 ** 31, tone[1]) if tone else (0, 0)
        b = array.array("i", bytes(rate * secs * 8))
        for i in range(rate * secs):
            t = a * math.sin(2 * math.pi * f * i / rate)
            k = ticks and i % (rate // 10) < 48 and 10 ** (ticks / 20) * 2 ** 31 * math.sin(i)
            b[2 * i] = int(rnd.gauss(0, s) + t + (k or 0) + 1e6) >> 8 << 8
            b[2 * i + 1] = int(rnd.gauss(0, s)) >> 8 << 8
        return b.tobytes()

    def near(what, got, want, by):
        print(f"{'ok ' if abs(got - want) <= by else 'BAD'} {what}: {got:.1f}, expected {want:.1f}")
        return abs(got - want) <= by

    quiet = analyse(make(-99), rate)
    tone = analyse(make(-99, tone=(-80, 1000)), rate)
    ticks = analyse(make(-99, ticks=-60), rate)
    dead = analyse(bytes(rate * secs * 8), rate)
    in_band = 10 * math.log10(19980 / 24000)
    ok = [near("white noise at -99 dB, 20 Hz to 20 kHz", quiet[0]["noise"], -99 + in_band, .2),
          *(near(f"ear at {f} Hz (table of IEC 61672)", db(a_weight(f)), want, .1)
            for f, want in ((100, -19.1), (1000, 0), (2500, 1.3), (10000, -2.5))),
          near("the same as heard", quiet[1]["a"], -99 + db(sum(a_weight(f) for f in range(20, 20000)) / 24000), .2),
          near("tone at -80 dB", tone[0]["tone"], -80, 1.5), near("its frequency", tone[0]["tone_hz"], 1000, 6),
          near("other channel stays quiet", tone[1]["noise"], -99 + in_band, .2),
          near("ticks of 1 ms at -60 dB, in 5 ms", ticks[0]["tick"], -67, 1), near("between them", ticks[0]["usual"], -99, .5)]
    for what, results, good in (("quiet", {"off": quiet, "send": quiet}, True), ("tone while sending", {"off": quiet, "send": tone}, False),
                                ("ticks while sending", {"off": quiet, "send": ticks}, False), ("tone always", {"off": tone, "send": tone}, False),
                                ("no ADC", {"off": dead}, False)):
        got, text = verdict(results)
        ok.append(got == good)
        print(f"{'ok ' if got == good else 'BAD'} {what}: {text}")
    sys.exit(not all(ok))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("host", nargs="?")
    p.add_argument("--image", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "build/linein_test.bin"))
    p.add_argument("--secs", type=int, default=8, help="per recording, up to 10")
    p.add_argument("--save", metavar="FOLDER", help="keep the recordings as WAV files, to listen to")
    p.add_argument("--stay", action="store_true", help="leave the test program running, for another try")
    p.add_argument("--self-test", action="store_true")
    a = p.parse_args()
    if a.self_test:
        self_test()
    if not a.host:
        p.error("which speaker?")
    host = socket.gethostbyname(a.host)    # the test program has no name in the network, but keeps the address
    install(host, a.image)
    wait(host, lambda s: s.get("test") == "linein", "test program", 60)
    recordings = {}
    try:
        for mode, name in MODES:
            print(f"recording, {name} ...")
            recordings[mode] = record(host, mode, a.secs)
    finally:
        if not a.stay:
            try:
                ask(host, "/back", b"")
                print("Aria's own program starts again")
            except OSError:
                print("no answer: pull the plug and put it back, then Aria's own program starts again")
    if a.save:
        os.makedirs(a.save, exist_ok=True)
        for mode, (raw, rate) in recordings.items():
            save(a.save, mode, raw, rate)
    results = {mode: analyse(*r) for mode, r in recordings.items()}
    table(results)
    good, text = verdict(results)
    print("\n" + text)
    sys.exit(not good)


if __name__ == "__main__":
    main()
