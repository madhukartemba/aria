#!/usr/bin/env python3
"""Sends sound to an Aria with a low delay, as the phone app does (firmware/main/live.c), and shows how it goes:

    tools/live.py aria.local [--seconds 20] [--tone 440] [--chunk 1] [--hang 0.05]

Without --tone it is silence. --chunk: packets sent at once, as a phone does. --hang: seconds without
sending, every five seconds. Plain Python; a computer on a cable is a better judge of Aria than one on Wi-Fi."""
import argparse, json, math, random, select, socket, struct, threading, time, urllib.request

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("host")
ap.add_argument("--seconds", type=float, default=20)
ap.add_argument("--tone", type=float, default=0)
ap.add_argument("--chunk", type=int, default=1)
ap.add_argument("--hang", type=float, default=0)
a = ap.parse_args()

N, RATE = 240, 48000
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.IPPROTO_IP, socket.IP_TOS, 0xB8)
s.connect((a.host, 7776))
session, frame, state, trips = random.randrange(1, 2**31), 0, None, []
start = time.monotonic()
hung = start


def answers():
    global state
    while select.select([s], [], [], 0)[0]:
        magic, version, state, of, sent, delay, gaps = struct.unpack("<HBBIIHH", s.recv(64))
        trips.append(((int(time.monotonic() * 1e6) & 0xFFFFFFFF) - sent) / 1000)



def show():
    while True:
        time.sleep(2)
        try:
            st = json.load(urllib.request.urlopen(f"http://{a.host}/status", timeout=2))
            print(st["source"], st["state"], "underruns", st["underruns"], st["live"], flush=True)
        except OSError as e:
            print("status:", e)


threading.Thread(target=show, daemon=True).start()
while time.monotonic() - start < a.seconds and state in (None, 0):
    for _ in range(a.chunk):
        pcm = b"".join(struct.pack("<hh", *[int(3000 * math.sin(2 * math.pi * a.tone * (frame + i) / RATE))] * 2) for i in range(N)) if a.tone else bytes(4 * N)
        rtt = int(min(trips[-10:]) * 10) if trips else 0
        s.send(struct.pack("<HBBIIHHHHI", 0x4C41, 1, 0, session, frame, N, 50 * a.chunk, rtt, 0, int(time.monotonic() * 1e6) & 0xFFFFFFFF) + pcm)
        frame += N
    if a.hang and time.monotonic() - hung > 5:
        time.sleep(a.hang)
        hung = time.monotonic()
    while (left := start + (frame + a.chunk * N) / RATE - time.monotonic()) > 0:
        time.sleep(min(left, 0.002))
        answers()
s.send(struct.pack("<HBBIIHHHHI", 0x4C41, 1, 1, session, 0, 0, 0, 0, 0, 0))
print("state", state, "round trip %.1f ms" % min(trips) if trips else "no answer")
