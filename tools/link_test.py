#!/usr/bin/env python3
"""How well do packets get from one Aria to another, directly (ESP-NOW) or through the router (UDP)?
Needs firmware with ARIA_LINK_TEST on both.

    tools/link_test.py SENDER RECEIVER [--n 4000] [--gap 5000] [--size 250] [--save FILE] [case...]

Cases: udp, or broadcast/unicast and the rate in Mbit/s (6 9 12 18 24 36 48 54, 1 2 11, 0: not set): b24 u24 udp. r and R: the same as b
and u without esp_now_send.
"Late" is measured against the fastest packets, as nothing knows the real travel time.
"""
import argparse, json, struct, sys, time, urllib.request

RATES = {0: 99, 1: 0x00, 2: 0x01, 11: 0x03, 48: 0x08, 24: 0x09, 12: 0x0A, 6: 0x0B, 54: 0x0C, 36: 0x0D, 18: 0x0E, 9: 0x0F}
REC = struct.Struct("<Iiqq")


def ask(host, path, post=False, raw=False):
    req = urllib.request.Request(f"http://{host}{path}", data=b"" if post else None, method="POST" if post else "GET")
    with urllib.request.urlopen(req, timeout=20) as r:
        b = r.read()
    return b if raw or post else json.loads(b)


def lateness(recs):
    """ms after the fastest packets, with the two clocks' drift taken out: a line under all points."""
    pts = [((t - recs[0][2]) / 1e6, r - t) for _, _, t, r in recs]
    end = pts[-1][0] or 1
    # the lowest point of each of 20 stretches, then the line through two of them that is under all
    low = []
    for k in range(20):
        part = [p for p in pts if k * end / 20 <= p[0] <= (k + 1) * end / 20]
        if part: low.append(min(part, key=lambda p: p[1]))
    best = None
    for i, a in enumerate(low):
        for b in low[i + 1:]:
            if b[0] - a[0] < end / 4: continue
            m = (b[1] - a[1]) / (b[0] - a[0])
            if abs(m) > 100: continue        # ppm
            c = min(y - m * x for x, y in pts)
            area = sum(y - m * x - c for x, y in low)
            if best is None or area < best[0]: best = (area, m, c)
    _, m, c = best or (0, 0, min(y for _, y in pts))
    return [(y - m * x - c) / 1e3 for x, y in pts], m


def analyse(recs, n, gap_ms):
    first = {}
    late, ppm = lateness(recs)
    for (seq, rssi, _, _), l in zip(recs, late):
        first.setdefault(seq, l)
    s = sorted(first.values())
    q = lambda p: s[min(len(s) - 1, int(p * len(s)))]
    runs, run = [], 0
    for i in range(n):
        if i in first: 
            if run: runs.append(run)
            run = 0
        else: run += 1
    if run: runs.append(run)
    out = {"lost_pct": 100 * (n - len(first)) / n, "bursts": len(runs), "longest_ms": max(runs, default=0) * gap_ms,
           "p50": q(.5), "p99": q(.99), "p999": q(.999), "max": s[-1], "ppm": ppm,
           "rssi": sum(r[1] for r in recs) / len(recs)}
    # Every packet also carries the sound of k earlier ones (sent again `every` packets later): how much
    # is still missing when it has to be there within `budget` ms?
    for copies, every in ((1, 1), (2, 1), (2, 2), (3, 2), (3, 3)):
        for budget in (5, 10, 15, 20, 30, 50):
            missing = 0
            for i in range(n):
                if not any(first.get(i + c * every, 1e9) + c * every * gap_ms <= budget for c in range(copies)
                           if i + c * every < n): missing += 1
            out[f"x{copies}/{every}@{budget}"] = 100 * missing / n
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sender"); ap.add_argument("receiver"); ap.add_argument("cases", nargs="*")
    ap.add_argument("--n", type=int, default=4000); ap.add_argument("--gap", type=int, default=5000, help="us")
    ap.add_argument("--size", type=int, default=250); ap.add_argument("--save"); ap.add_argument("--one", action="store_true", help="a packet only after the one before is confirmed")
    a = ap.parse_args()
    mac = ask(a.receiver, "/status")["id"]
    saved = []
    print(f"{'':6}{'lost %':>8}{'bursts':>7}{'longest':>9}{'late p50':>9}{'p99':>7}{'p99.9':>7}{'max':>7}  missing % with 1, 2, 3 copies "
          f"within 10 / 15 / 20 / 30 ms{'':3}sender")
    for case in a.cases or ["udp", "b24", "u24"]:
        for h in (a.receiver, a.sender): ask(h, "/api/link?do=listen", post=True)
        to = f"ip={a.receiver}" if case == "udp" else \
            f"mac={'ffffffffffff' if case[0] in 'br' else mac}&raw={int(case[0] in 'rR')}&rate={RATES[int(case[1:])]}"
        before = ask(a.receiver, "/api/link")
        ask(a.sender, f"/api/link?do=send&{to}&size={a.size}&gap={a.gap}&n={a.n}&one={int(a.one)}", post=True)
        time.sleep(a.n * a.gap / 1e6 + 1)
        tx = ask(a.sender, "/api/link")
        raw = ask(a.receiver, "/api/link?log=1", raw=True)
        rx = ask(a.receiver, "/api/link")
        recs = list(REC.iter_unpack(raw))
        if not recs or (tx["sending"]):
            print(case, "nothing arrived", tx, before, flush=True); continue
        r = analyse(recs, a.n, a.gap / 1e3)
        saved.append({"case": case, "size": a.size, "gap": a.gap, "n": a.n, "tx": tx, "recs": recs, "result": r})
        def row(k): return "/".join(f"{r[f'{k}@{b}']:.2f}" for b in (10, 15, 20, 30))
        print(f"{case:6}{r['lost_pct']:8.2f}{r['bursts']:7}{r['longest_ms']:7.0f}ms{r['p50']:9.2f}{r['p99']:7.1f}{r['p999']:7.1f}{r['max']:7.1f}"
              f"  {row('x1/1')}  {row('x2/2')}  {row('x3/2')}  refused {tx['refused']} failed {tx['failed']} skipped {tx['skipped']} worst call {tx['worst_us']} us, rssi {r['rssi']:.0f}, {rx['len']} bytes, {rx['bad']} bad", flush=True)
    if a.save: json.dump(saved, open(a.save, "w"))


if __name__ == "__main__":
    main()
