#!/usr/bin/env python3
"""Play audio on one or more Arias in time with each other; this computer is the leader.

    tools/sync.py song.flac 192.168.0.50 192.168.0.51
    tools/sync.py --tone 440 aria.local            # quiet test sine
    tools/sync.py --probe aria.local               # needs firmware with ARIA_SYNC_PROBE

Needs ffmpeg for files and URLs. docs/sync.md describes the protocol.
"""
import argparse, math, os, random, socket, statistics, struct, subprocess, sys, threading, time

PORT = 7778
HELLO, AUDIO, END, TIME_REQ, TIME_RESP, RESEND, REPORT, PROBE = range(1, 9)
HDR = struct.Struct("<2sBBI")
AUDIO_HDR = struct.Struct("<IIHBBq")
REPORT_BODY = struct.Struct("<BBiiffIIIIIIIII")


def now_us():
    return time.monotonic_ns() // 1000


class Leader:
    def __init__(self, hosts, rate, bits, lead_ms, drop):
        self.hosts = [(socket.gethostbyname(h), PORT) for h in hosts]
        self.rate, self.bits, self.lead = rate, bits, lead_ms * 1000
        self.drop = drop / 100
        self.frame_bytes = 4 if bits == 16 else 6
        self.frames = 352 if bits == 16 else 240      # per packet; fits an Ethernet frame
        self.session = random.getrandbits(32) or 1
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.IPPROTO_IP, socket.IP_TOS, 0xB8)
        self.sock.bind(("", 0))
        self.sent = {}                                # recent packets, for resending
        self.reports, self.probes = {}, []
        self.on_report = None
        threading.Thread(target=self._serve, daemon=True).start()

    def packet(self, kind, body=b""):
        return HDR.pack(b"AS", 1, kind, self.session) + body

    def send_all(self, pkt, lossy=False):
        for h in self.hosts:
            if not (lossy and random.random() < self.drop):
                self.sock.sendto(pkt, h)

    def _serve(self):
        """Answers clock requests, resends lost packets, collects reports."""
        while True:
            data, addr = self.sock.recvfrom(2048)
            t2 = now_us()
            if len(data) < HDR.size:
                continue
            magic, ver, kind, session = HDR.unpack_from(data)
            if magic != b"AS" or session != self.session:
                continue
            body = data[HDR.size:]
            if kind == TIME_REQ:
                t1, = struct.unpack("<q", body)
                self.sock.sendto(self.packet(TIME_RESP, struct.pack("<qqq", t1, t2, now_us())), addr)
            elif kind == RESEND:
                seq, mask = struct.unpack("<IQ", body)
                for n in range(64):
                    pkt = self.sent.get(seq + n) if mask >> n & 1 else None
                    if pkt and random.random() >= self.drop:
                        self.sock.sendto(pkt[:19] + b"\x01" + pkt[20:], addr)   # flags: sent again
            elif kind == REPORT:
                v = REPORT_BODY.unpack_from(body)          # newer firmware adds its ID
                keys = ("clock_ready playing error_us peak_us ppm skew_ppm clock_error_us rtt_min_us received "
                        "recovered lost late resend_requests resyncs buffered_ms").split()
                self.reports.setdefault(addr[0], []).append(dict(zip(keys, v)))
                if self.on_report:
                    self.on_report(addr[0], self.reports[addr[0]][-1])
            elif kind == PROBE:
                self.probes.append((addr[0], struct.unpack("<q", body)[0]))

    def play(self, chunks):
        """chunks yields packets of samples; each plays at start + n * frames / rate."""
        hello = self.packet(HELLO, AUDIO_HDR.pack(0, self.rate, self.frames,
                                                  1 if self.bits == 16 else 2, 0, 0))
        for _ in range(7):                            # lets the followers learn our clock first
            self.send_all(hello)
            time.sleep(0.1)
        self.start = now_us() + self.lead + 50000
        seq = 0
        size = self.frames * self.frame_bytes
        for pcm in chunks:
            at = self.start + round(seq * self.frames * 1e6 / self.rate)
            pkt = self.packet(AUDIO, AUDIO_HDR.pack(seq, self.rate, self.frames,
                              1 if self.bits == 16 else 2, 0, at) + pcm.ljust(size, b"\0"))
            wait = at - self.lead - now_us()
            if wait > 0:
                time.sleep(wait / 1e6)
            self.sent[seq] = pkt
            self.sent.pop(seq - 1000, None)
            self.send_all(pkt, lossy=True)
            seq += 1
        end = self.packet(END, struct.pack("<I", seq))
        while now_us() < self.start + seq * self.frames * 1e6 / self.rate + 100000:
            self.send_all(end)
            time.sleep(0.05)

    def generated(self, sample, seconds):
        """Packets from a function of the frame number (-1..1), the same on both channels."""
        n = 0
        while n < seconds * self.rate:
            out = bytearray()
            for i in range(n, n + self.frames):
                if self.bits == 16:
                    out += struct.pack("<h", round(sample(i) * 32767)) * 2
                else:
                    out += struct.pack("<i", round(sample(i) * 8388607))[:3] * 2
            n += self.frames
            yield bytes(out)

    def decoded(self, source):
        fmt = "s16le" if self.bits == 16 else "s24le"
        p = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin", "-i", source, "-vn",
                              "-f", fmt, "-ar", str(self.rate), "-ac", "2", "-"], stdout=subprocess.PIPE)
        size = self.frames * self.frame_bytes
        while chunk := p.stdout.read(size):
            yield chunk


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("source", nargs="?", help="file or URL")
    ap.add_argument("hosts", nargs="*")
    ap.add_argument("--tone", type=float, metavar="HZ")
    ap.add_argument("--probe", action="store_true", help="clicks, timed at the I2S pin")
    ap.add_argument("--seconds", type=float, default=30, help="for --tone and --probe")
    ap.add_argument("--rate", type=int, default=44100)
    ap.add_argument("--bits", type=int, default=16, choices=(16, 24))
    ap.add_argument("--lead", type=int, default=200, help="ms between sending and hearing")
    ap.add_argument("--drop", type=float, default=0, help="%% of packets to lose, for testing")
    ap.add_argument("--every", type=int, default=1, help="print every n-th report")
    a = ap.parse_args()
    hosts = ([a.source] if a.source and (a.tone or a.probe) else []) + a.hosts
    if not hosts or not (a.source or a.tone or a.probe):
        ap.error("give a source and at least one speaker")

    lead = Leader(hosts, a.rate, a.bits, a.lead, a.drop)
    count = {}

    def show(host, r):
        count[host] = count.get(host, 0) + 1
        if count[host] % a.every == 0:
            print(f"{host}  {'playing' if r['playing'] else 'waiting'}  error {r['error_us']:+5d} us (peak "
                  f"{r['peak_us']:+5d})  trim {r['ppm']:+7.2f} ppm  clock ±{r['clock_error_us']} us, rtt "
                  f"{r['rtt_min_us']} us  buffer {r['buffered_ms']} ms  lost {r['lost']} recovered {r['recovered']} "
                  f"resyncs {r['resyncs']}", flush=True)
    lead.on_report = show

    gap = a.rate // 2
    try:
        if a.probe:
            lead.play(lead.generated(lambda i: 0.0005 if i % gap == 0 else 0, a.seconds))
        elif a.tone:
            w = 2 * math.pi * a.tone / a.rate
            lead.play(lead.generated(lambda i: 0.05 * math.sin(w * i), a.seconds))
        else:
            lead.play(lead.decoded(a.source))
    except KeyboardInterrupt:
        lead.send_all(lead.packet(END, struct.pack("<I", 0)))
    if a.probe:
        for host, _ in lead.hosts:
            d = []
            for h, at in lead.probes:
                k = round((at - lead.start) / 5e5)
                if h == host and k >= 0:
                    d.append(at - lead.start - k * 5e5)
            late = d[len(d) // 3:]
            if len(late) > 2:
                print(f"{host}: {len(d)} clicks timed; after settling {statistics.mean(late):+.0f} us from the "
                      f"schedule, spread {statistics.pstdev(late):.0f} us, range {min(late):+.0f}..{max(late):+.0f} us")
            else:
                print(f"{host}: no clicks timed (firmware without ARIA_SYNC_PROBE?)")


if __name__ == "__main__":
    main()
