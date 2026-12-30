#!/usr/bin/env python3
"""Tests grouped playback on a PC: runs the real audio.c, sync.c and group.c as several
speakers (group_sim.c), each with a clock of its own, on a network that delays and loses
packets, and compares when their DACs play each sample. Run it after any change to these files:

    firmware/test/group_test.py            # about a minute; needs a C compiler
    firmware/test/group_test.py seek usb   # only these; --keep shows where the logs are
"""
import array, bisect, cmath, json, math, os, random, shutil, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN = os.path.join(HERE, "..", "main")
STUBS = """driver/gpio.h driver/i2s_std.h esp_attr.h esp_check.h esp_err.h esp_heap_caps.h esp_log.h esp_random.h
esp_timer.h freertos/FreeRTOS.h freertos/idf_additions.h freertos/queue.h freertos/semphr.h freertos/task.h
lwip/sockets.h mdns.h name.h net.h nvs.h sdkconfig.h soc/i2s_struct.h""".split()


def build(tmp, *extra):
    src = os.path.join(tmp, "src")     # copies, so that "name.h" and "net.h" can be stubs as well
    os.makedirs(src)
    for f in "audio.c audio.h sync.c sync.h sync_core.c sync_core.h sync_proto.h group.c group.h sleep.h eq.h leds.h output_delay.h direct.h link_codec.c link_codec.h stretch.c stretch.h".split():
        shutil.copy(os.path.join(MAIN, f), src)
    for s in STUBS:
        path = os.path.join(src, s)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write('#pragma once\n#include "group_sim.h"\n')
    exe = os.path.join(tmp, "group_sim")
    subprocess.run(["cc", "-std=gnu11", "-O2", "-g", "-Wall", "-Wno-unknown-warning-option", "-Wno-format", "-D_GNU_SOURCE",
                    "-I", src, "-I", HERE, os.path.join(HERE, "group_sim.c"),
                    *(os.path.join(src, f) for f in ("audio.c", "sync.c", "sync_core.c", "group.c", "link_codec.c", "stretch.c")),
                    *extra, "-lm", "-lpthread", "-o", exe], check=True)
    return exe


class Speaker:
    def __init__(self, test, number, ppm, loss, jitter):
        self.no, self.ip = number, f"10.77.0.{number}"
        self.out = os.path.join(test.tmp, f"{test.name}-{number}-{random.random()}.txt")
        self.log = open(os.path.join(test.tmp, f"{test.name}-{number}.log"), "a")
        self.p = subprocess.Popen([test.exe, str(number), str(test.base), str(ppm), str(loss), str(jitter), self.out],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, text=True)

    def tell(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()

    def ask(self, line):
        self.tell(line)
        return self.p.stdout.readline().strip()

    def stats(self):
        return json.loads(self.ask("stats"))

    def quit(self):
        if self.p.poll() is None:
            self.p.stdin.close()
            self.p.wait(5)

    def played(self):
        """[(time us, first frame, frames, rate, low byte ok)]"""
        with open(self.out) as f:
            rows = [line.split() for line in f]
        return [(float(a), int(b), int(c), float(d), e == "1") for a, b, c, d, e in rows]


class Test:
    def __init__(self, exe, tmp, name, base):
        self.exe, self.tmp, self.name, self.base = exe, tmp, name, base
        self.lines, self.failed, self.speakers = [], 0, []

    def check(self, ok, text):
        self.lines.append(("ok    " if ok else "FAIL  ") + f"{self.name}: {text}")
        self.failed += not ok

    def speaker(self, number, ppm=0.0, loss=1.0, jitter=300):
        s = Speaker(self, number, ppm, loss, jitter)
        self.speakers.append(s)
        return s

    def group(self, ppms, loss=1.0, jitter=300, lead=True):
        s = [self.speaker(i + 1, p, loss, jitter) for i, p in enumerate(ppms)]
        time.sleep(0.3)
        s[0].tell("lead")
        if lead:
            self.check(s[0].ask("group " + " ".join(x.ip for x in s[1:])) == "ok", "group made")
        return s

    def compare(self, leader, other, first, last, limit_us, what, holes=0, skip_s=0.0, bits=16, early_ms=0):
        """The other speaker plays frames first..last when the leader does. Where the leader breaks
        off, the other one may play some ms more, which the leader plays later on ("extra").
        early_ms: it is to play that much before the leader."""
        lead = [r for r in leader.played() if r[1] + r[2] > first and r[1] < last]
        mine = [r for r in other.played() if r[1] + r[2] > first and r[1] < last]
        if not lead or not mine:
            return self.check(False, f"{what}: nothing played (leader {len(lead)}, other {len(mine)})")
        begins = mine[0][0]
        lead.sort(key=lambda r: r[1])
        starts = [r[1] for r in lead]
        errors, missing, extra, low_ok = [], 0, 0, True
        for i, (at, frame, count, rate, low) in enumerate(mine):
            mid = frame + count // 2
            k = bisect.bisect_right(starts, mid) - 1
            if k >= 0 and mid < lead[k][1] + lead[k][2] and at - begins >= skip_s * 1e6:
                e = at + (mid - frame) * 1e6 / rate - lead[k][0] - (mid - lead[k][1]) * 1e6 / lead[k][3] + early_ms * 1000
                if e < -100000 and holes:
                    extra += count
                else:
                    errors.append(e)
            low_ok &= low or bits == 16
            if i and frame != mine[i - 1][1] + mine[i - 1][2]:
                missing += 1
        if not errors:
            return self.check(False, f"{what}: nothing in common")
        worst = max(errors, key=abs)
        rms = (sum(e * e for e in errors) / len(errors)) ** 0.5
        self.check(abs(worst) <= limit_us and missing <= holes and low_ok and extra <= holes * 1500,
                   f"{what}: at most {worst:+.0f} us off ({rms:.0f} rms, limit {limit_us}), {missing} holes, {extra} extra, "
                   f"from {(begins - lead[0][0]) / 1e3:+.0f} ms after the leader")

    def whole(self, s, first, last, what):
        """Every frame first..last is played once, in order."""
        rows = [r for r in s.played() if r[1] + r[2] > first and r[1] < last]
        gaps = sum(a[1] + a[2] != b[1] for a, b in zip(rows, rows[1:]))
        end = rows[-1][1] + rows[-1][2] if rows else 0
        got = rows[0][1] if rows else -1
        self.check(rows and got <= first + 300 and end >= last - 300 and not gaps,
                   f"{what}: frames {got}..{end} of {first}..{last}, {gaps} gaps")


def airplay(t):
    """A push source whose clock is 70 ppm fast: the DACs follow it, nothing is dropped."""
    a, b, c = t.group([12, -25, 31], loss=2)
    a.tell("play 44100 16 push 70 2000 40 1000")
    time.sleep(38)
    members = json.loads(a.ask("json"))["members"]
    t.check([m["state"] for m in members] == ["playing"] * 2, f"members {members}")
    s = a.stats()
    t.check(s["drops"] == 0 and s["underruns"] == 0, f"leader {s}")
    st = b.stats()
    t.check(st["recovered"] > 20 and st["resyncs"] == 0 and st["lost"] == 0, f"follower {st}")
    for x in t.speakers: x.quit()
    t.whole(a, 1000, 1000 + 44100 * 34, "leader")
    for x in (b, c):
        t.compare(a, x, 1000, 1000 + 44100 * 34, 300, f"speaker {x.no} from the start")
        t.compare(a, x, 1000, 1000 + 44100 * 34, 120, f"speaker {x.no} after 8 s", skip_s=8)


def hires(t):
    """96 kHz, 24 bits, four other speakers, played to its end; then another rate at once."""
    s = t.group([5, -18, 22, -9, 14], loss=1)
    time.sleep(1)   # they learn the clock
    s[0].tell("play 96000 24 pull 0 1000 20 1000")
    time.sleep(21.3)
    s[0].tell("play 22050 16 pull 0 1000 5 9000000")
    time.sleep(8)
    for x in s: x.quit()
    t.whole(s[0], 1000, 1000 + 96000 * 20, "leader")
    for x in s[1:]:
        t.whole(x, 1000, 1000 + 96000 * 20, f"speaker {x.no}")
        t.compare(s[0], x, 1000, 1000 + 96000 * 20, 300, f"speaker {x.no}", bits=24)
        t.compare(s[0], x, 9000000, 9000000 + 22050 * 5, 300, f"speaker {x.no}, next one at 22.05 kHz")


def seek(t):
    """Pause, seek, a tone in between: everybody stops and goes on together."""
    a, b = t.group([20, -20])
    time.sleep(1)
    a.tell("play 48000 16 pull 0 1000 60 1000")
    time.sleep(5)
    a.tell("pause 1")
    time.sleep(1.5)
    paused = b.stats()["source"]
    a.tell("pause 0")
    time.sleep(4)
    a.tell("flush")
    time.sleep(4)
    a.tell("tone")
    time.sleep(4)
    a.tell("stop")
    time.sleep(0.5)
    t.check(paused == "" and b.stats()["source"] == "", "the other one is free while paused and after a stop")
    t.check(b.stats()["leader"] == a.ip, "it stays in the group")
    # Something new, and that to its end.
    a.tell("play 44100 16 pull 0 1000 4 7000000")
    time.sleep(6)
    for x in t.speakers: x.quit()
    t.compare(a, b, 1000, 6000000, 300, "with three breaks", holes=8)
    t.whole(b, 7000000, 7000000 + 44100 * 4, "the next one")
    t.compare(a, b, 7000000, 7000000 + 44100 * 4, 200, "the next one")
    late = [r[0] for r in b.played()][0] - [r[0] for r in a.played()][0]
    t.check(abs(late) < 20000, f"starts with the leader ({late / 1000:+.1f} ms)")


def usb(t):
    """Little buffered (50 ms): grouping while it plays makes room; also 24 bits at 48 kHz."""
    a, b = t.group([-30, 30], lead=False)
    a.tell("play 48000 24 push -60 50 25 1000")
    time.sleep(3)
    before = a.stats()
    t.check(before["target_ms"] == 50, f"alone: {before}")
    t.check(a.ask("group 10.77.0.2") == "ok", "grouped while playing")
    time.sleep(12)
    s = a.stats()
    t.check(s["target_ms"] == 250 and s["underruns"] == 0 and 150 < s["buffered_ms"] < 350, f"in a group: {s}")
    t.check(a.ask("group") == "ok", "ungrouped while playing")
    time.sleep(1.5)
    t.check(b.stats()["leader"] == "" and a.stats()["state"] == "playing", f"plays on alone: {a.stats()}, {b.stats()}")
    t.check(a.ask("group 10.77.0.2") == "ok", "and grouped again")
    time.sleep(6)
    for x in t.speakers: x.quit()
    t.compare(a, b, 1000, 1000 + 48000 * 24, 300, "speaker 2", holes=1, bits=24)


def join(t):
    """Others join and leave a playing one without a gap; bad addresses are refused."""
    a, b, c = t.group([8, -14, 27], lead=False)
    a.tell("play 44100 16 push 0 2000 60 1000")
    time.sleep(4)
    for bad, why in (("10.77.0.1", "itself"), ("8.8.8.8", "another network"), ("kitchen", "a name"),
                     ("10.77.0.2 10.77.0.3 10.77.0.4 10.77.0.5 10.77.0.6", "five")):
        r = a.ask("group " + bad)
        t.check(r != "ok", f"{why}: {r}")
    a.ask("group 10.77.0.2,10.77.0.2")
    time.sleep(5)
    a.ask("group 10.77.0.2\n10.77.0.3".replace("\n", " "))
    time.sleep(5)
    a.ask("group 10.77.0.3")
    time.sleep(2)
    t.check(b.stats()["leader"] == "" and c.stats()["source"] == "sync", "speaker 2 has left, speaker 3 plays on")
    a.tell("flush")
    time.sleep(2)
    c.tell("cut 1")   # off the network for longer than the timeout
    time.sleep(5)
    away = json.loads(a.ask("json"))["members"][0]["state"]
    c.tell("cut 0")
    time.sleep(4)
    t.check(away == "away" and c.stats()["source"] == "sync", f"it was {away}, and is back")
    for x in t.speakers: x.quit()
    t.compare(a, b, 1000, 1 << 30, 300, "speaker 2")
    t.compare(a, c, 1000, 8900000, 300, "speaker 3", holes=8)


def restart(t):
    """The group is remembered; a member with a new address is found by its ID."""
    a, b = t.group([3, -3])
    time.sleep(4)
    saved = a.ask("saved")
    t.check(saved == "000000000002 10.77.0.2|", f"saved: {saved}")
    a.quit()
    # Speaker 3 has the old address of speaker 4, and 4 has moved.
    c, d = t.speaker(3), t.speaker(4)
    e = t.speaker(5)
    time.sleep(0.3)
    e.tell("nvs 000000000004 10.77.0.3")
    e.tell("lead")
    e.tell("play 44100 16 pull 0 1000 20 1000")
    time.sleep(12)
    t.check(json.loads(e.ask("json"))["members"][0]["address"] == d.ip, "found at its new address")
    t.check(c.stats()["leader"] == "" and d.stats()["source"] == "sync", "the right one plays")
    t.check(not c.played(), "the wrong one never did")
    for x in t.speakers: x.quit()
    t.compare(e, d, 1000, 1000 + 44100 * 11, 300, "after the search")


def resume(t):
    """AirPlay is paused until the output sleeps, then goes on."""
    a, b = t.group([12, -25])
    a.tell("play 44100 16 push 20 2000 60 1000")
    time.sleep(6)
    a.tell("hold 1")
    a.tell("flush")
    time.sleep(6)
    t.check(b.stats()["source"] == "", "the other one is free while paused")
    a.tell("hold 0")
    time.sleep(10)
    st = b.stats()
    t.check(st["source"] == "sync" and st["received"] > 500 and st["lost"] == 0, f"it goes on: {st}")
    for x in t.speakers: x.quit()
    t.compare(a, b, 1000, 1 << 30, 300, "before and after", holes=1)


def unread(t):
    """Packets that still come after the end of a group are read: on an Aria each one that waits
    keeps a Wi-Fi receive buffer, and without any left it is off the network."""
    a, b = t.group([6, -9])
    a.tell("play 44100 16 push 0 2000 20 1000")
    time.sleep(4)
    def waiting():
        return [tuple(map(int, x.split(":"))) for x in a.ask("unread").split()]
    out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    for what in ("in a group", "after its end"):
        ports = [port for port, _ in waiting()]
        for i in range(100):
            for port in ports: out.sendto(b"late" * 8, ("127.0.0.1", port))
            time.sleep(0.002)
        time.sleep(0.3)
        left = waiting()
        t.check(len(ports) == 2 and not any(n for _, n in left), f"nothing waits {what}: {left}")
        if what == "in a group":
            a.ask("group")
            time.sleep(1)
    t.check(a.ask("group 10.77.0.2") == "ok", "a new group")
    time.sleep(3)
    t.check(b.stats()["source"] == "sync", "it plays")
    for x in t.speakers: x.quit()


def vanish(t):
    """A speaker loses its power: next to nothing more is sent to it, since the router would block the Wi-Fi with it."""
    a, b, c = t.group([10, -12, 25])
    a.tell("play 48000 24 pull 0 1000 40 1000")
    time.sleep(6)
    b.tell("cut 1")
    before = int(a.ask("sent 2")), int(a.ask("sent 3"))
    time.sleep(5)
    gone, other = int(a.ask("sent 2")) - before[0], int(a.ask("sent 3")) - before[1]
    t.check(gone <= 30, f"{gone} packets for the one that is gone (0.12 s are 24)")
    t.check(950 < other < 1100, f"{other} for the other one")
    b.tell("cut 0")
    time.sleep(10)
    st = c.stats()
    t.check(st["lost"] == 0 and st["resyncs"] == 0, f"the other one plays on: {st}")
    one, two = b.stats(), (time.sleep(3), b.stats())[1]
    t.check(two["source"] == "sync" and two["lost"] == one["lost"] and two["received"] - one["received"] > 550, f"it is back: {two}")
    for x in t.speakers: x.quit()
    t.compare(a, c, 1000, 1000 + 48000 * 20, 300, "speaker 3", bits=24)


def freeze(t):
    """The Wi-Fi to one speaker stands still for a moment, again and again: nothing is lost or sent twice."""
    a, b, c = t.group([10, -12, 25], loss=0, jitter=20)
    time.sleep(1)   # they learn the clock
    a.tell("play 48000 24 pull 0 1000 20 1000")
    time.sleep(4)
    before = int(a.ask("sent 2")), int(a.ask("sent 3")), b.stats()
    for ms in [60, 100, 140, 150, 120, 150, 90, 150, 130, 150]:
        a.tell(f"freeze 2 {ms}")
        b.tell(f"freeze 1 {ms}")
        time.sleep(1)
    st = b.stats()
    one, two = int(a.ask("sent 2")) - before[0], int(a.ask("sent 3")) - before[1]
    t.check(st["lost"] == before[2]["lost"] and st["resyncs"] == 0, f"nothing lost: {st}")
    t.check(abs(one - two) < 60, f"{one} packets to it, {two} to the other one")
    again = st["recovered"] - c.stats()["recovered"]   # both have the odd one that is overtaken
    t.check(again < 30, f"{again} more had to be sent again than to the other one")
    time.sleep(9)
    for x in t.speakers: x.quit()
    t.whole(b, 1000, 1000 + 48000 * 20, "speaker 2")


def jam(t):
    """Everything gets to one speaker too late: sending goes on only now and then, and as before once the way is free."""
    a, b, c = t.group([10, -12, 25], loss=0, jitter=20)
    a.tell("play 48000 24 pull 0 1000 40 1000")
    time.sleep(4)
    a.tell("slow 2 400")
    time.sleep(2)
    before = int(a.ask("sent 2")), int(a.ask("sent 3"))
    time.sleep(12)
    gone, other = int(a.ask("sent 2")) - before[0], int(a.ask("sent 3")) - before[1]
    t.check(gone < 250, f"{gone} packets to the one that gets them too late")
    t.check(2300 < other < 2500, f"{other} to the other one")
    a.tell("slow 2 0")
    time.sleep(10)
    one = b.stats()
    time.sleep(3)
    two, st = b.stats(), c.stats()
    t.check(two["lost"] == one["lost"] and two["received"] - one["received"] > 550, f"it plays again: {two}")
    t.check(st["lost"] == 0 and st["resyncs"] == 0, f"the other one played on: {st}")
    for x in t.speakers: x.quit()


def longjam(t):
    """The same for so long that the pauses are longer than what a speaker can keep: it must play again after them."""
    a, b, c = t.group([10, -15, 20], loss=0)
    time.sleep(1)
    a.tell("play 96000 24 pull 0 1000 60 1000")
    time.sleep(3)
    a.tell("slow 2 400")
    time.sleep(17)
    a.tell("slow 2 0")
    time.sleep(17)
    one = b.stats()
    time.sleep(3)
    two = b.stats()
    t.check(two["received"] - one["received"] > 1000 and two["lost"] == one["lost"], f"plays again: {one}, {two}")
    t.check(c.stats()["lost"] == 0, f"the third did not notice: {c.stats()}")
    for x in t.speakers: x.quit()


def delay(t):
    """Something slow is connected to a speaker's output: it plays that much before the others."""
    a, b, c = t.group([15, -20, 10])
    b.tell("delay 350")
    time.sleep(1.5)   # they learn the clock, and the leader the delay
    a.tell("play 44100 16 pull 0 1000 8 1000")
    time.sleep(10)
    st = b.stats()
    t.check(st["lost"] == 0 and st["resyncs"] == 0 and a.stats()["underruns"] == 0, f"350 ms: {st}")
    # Little buffered, set while it plays; then the leader's own output is late as well.
    b.tell("delay 0")
    time.sleep(1.5)
    a.tell("play 48000 24 push 40 50 22 5000000")
    time.sleep(5)
    before = a.stats()["target_ms"]
    b.tell("delay 480")
    time.sleep(6)
    s, lost = a.stats(), b.stats()["lost"]
    t.check(before == 250 and s["target_ms"] == 750 and 600 < s["buffered_ms"] < 850 and s["underruns"] == 0,
            f"buffered {before} ms before, then {s}")
    a.tell("delay 120")
    time.sleep(8)
    st = c.stats()
    t.check(b.stats()["lost"] == lost and st["lost"] == 0 and st["resyncs"] == 1, f"nothing lost afterwards, one step: {b.stats()}, {st}")
    time.sleep(6)
    for x in t.speakers: x.quit()
    t.whole(b, 1000, 1000 + 44100 * 8, "speaker 2")
    t.compare(a, b, 1000, 1000 + 44100 * 8, 300, "350 ms early", early_ms=350)
    t.compare(a, c, 1000, 1000 + 44100 * 8, 300, "the third one")
    first = 5000000
    t.compare(a, b, first, first + 48000 * 4, 300, "no delay", bits=24)
    t.compare(a, b, first + 48000 * 7, first + 48000 * 10, 300, "480 ms early", early_ms=480, bits=24)
    t.compare(a, c, first + 48000 * 7, first + 48000 * 10, 300, "the third one meanwhile", bits=24)
    t.compare(a, b, first + 48000 * 13, first + 48000 * 22, 300, "against a leader that is 120 ms late", early_ms=360, bits=24)
    t.compare(a, c, first + 48000 * 13, first + 48000 * 22, 300, "the third one after the leader", early_ms=-120, bits=24)
    t.whole(c, first + 48000 * 13, first + 48000 * 22, "the third one to its end")


def waves(speaker):
    """{second/10: (phase of the 1000 Hz, of the 330 Hz, amplitude, what is left)} of what was really heard"""
    with open(speaker.out + ".wave", "rb") as f:
        data = f.read()
    size, out, block = 16 + 480 * 4, {}, {}
    for o in range(0, len(data) - size + 1, size):
        at, rate = struct.unpack_from("<dd", data, o)
        block.setdefault(int(at // 100000), []).append((at, rate, array.array("f", data[o + 16:o + size])))
    for tenth, chunks in block.items():
        sums, energy, n, big = [0j, 0j], 0.0, 0, 0
        for at, rate, pcm in chunks:
            for i in range(240):
                for c, hz in ((0, 1000.0), (1, 330.0)):
                    v = pcm[2 * i + c]
                    sums[c] += v * cmath.exp(-2j * math.pi * hz * ((at + i * 1e6 / rate) % 1e6) / 1e6)
                    energy += v * v
            n += 240
        a = [2 * abs(s) / n for s in sums]
        out[tenth] = (cmath.phase(sums[0]), cmath.phase(sums[1]), a, energy / n - (a[0] ** 2 + a[1] ** 2) / 2)
    return out


def same_waves(t, a, others, first, last, limit_us=300):
    """Whether the others play what `a` does, at the same time. `others`: (speaker, how much earlier, us);
    from the tenth of a second `first` after its beginning to `last`"""
    wa = waves(a)
    for x, early in others:
        w, errors, rest, seen = waves(x), [], [], 0
        for k in sorted(set(wa) & set(w)):
            if not min(wa) + first < k < min(wa) + last or wa[k][2][0] < 0.45: continue
            seen += 1
            # 1000 Hz says it to the microsecond, 330 Hz which of its periods
            turn = lambda i, hz: ((w[k][i] - wa[k][i]) / (2 * math.pi) * 1e6 / hz - early + 5e5 / hz) % (1e6 / hz) - 5e5 / hz
            fine, rough = turn(0, 1000), turn(1, 330)
            errors.append(fine if abs(rough - fine) < 300 else rough)
            rest.append(max(0.0, w[k][3]))
        t.check(seen > (last - first) * 5 // 8 and max(map(abs, errors), default=1e9) < limit_us,
                f"speaker {x.no}: at most {max(errors, key=abs, default=0):+.0f} us off in {seen} tenths of a second")
        good = sorted(rest)[len(rest) * 8 // 10] if rest else 1
        t.check(good < 0.25 * 1e-3, f"speaker {x.no}: noise {10 * math.log10(good / 0.25 + 1e-12):.0f} dB")


def low(t):
    """Line-in straight to the others, coded: a short delay, in time, a lost packet does not matter."""
    a, b, c = t.group([14, -21, 9])
    for x in (a, b, c): x.tell("wave")
    b.tell("delay 40")
    a.tell("low 1")
    a.tell("air 5")
    time.sleep(1)
    a.tell("line 48000")
    time.sleep(2)
    first = json.loads(a.ask("json"))
    time.sleep(10)
    j, sa, sb = json.loads(a.ask("json")), a.stats(), b.stats()
    t.check(first["low"] and j["direct"] and all(m["direct"] for m in j["members"]), f"it goes directly: {j}")
    t.check(sa["buffered_ms"] < 80 and sa["underruns"] == 0, f"leader {sa}")
    t.check(75 < sa["heard_ms"] < 115, f"heard after {sa['heard_ms']} ms")   # speaker 2 has a delay of 40 ms of its own
    # Speaker 3 cannot hear it any more: all over the router again
    before = b.stats()["lost"], c.stats()["lost"]
    a.tell("air 100")
    time.sleep(9)
    j2 = json.loads(a.ask("json"))
    t.check(not j2["direct"] and a.stats()["buffered_ms"] > 200, f"without it over the router: {j2}")
    s2 = a.stats()   # the buffer, and 25 to 30 ms in the output
    t.check(15 < s2["heard_ms"] - s2["buffered_ms"] < 45, f"heard after {s2['heard_ms']} ms with {s2['buffered_ms']} in the buffer")
    a.tell("air 5")
    time.sleep(1)
    a.tell("play 44100 16 pull 0 1000 5 1000")   # other music does not change
    time.sleep(3)
    st = a.stats()
    t.check(st["buffered_ms"] > 200 and b.stats()["source"] == "sync", f"other music as before: {st}")
    for x in t.speakers: x.quit()
    same_waves(t, a, ((b, 40000), (c, 0)), 70, 110)
    t.check(before[0] <= 6 and before[1] <= 6, f"made up {before} of 1900 pieces with 5 % of the packets lost")


def usblow(t):
    """The same with USB: a computer with its own clock, which begins before there is a group."""
    a, b, c = t.group([30, -30, 12], lead=False)
    for x in (a, b, c): x.tell("wave")
    a.tell("low 1")
    a.tell("air 5")
    a.tell("usb 48000 -70")
    time.sleep(3)
    alone = a.stats()
    t.check(a.ask("group 10.77.0.2 10.77.0.3") == "ok", "grouped while playing")
    time.sleep(27)
    j, sa, sb = json.loads(a.ask("json")), a.stats(), b.stats()
    t.check(j["direct"] and all(m["direct"] and m["state"] == "playing" for m in j["members"]), f"it goes directly: {j}")
    t.check(sa["target_ms"] == alone["target_ms"] == 50 and 30 < sa["buffered_ms"] < 80 and sa["underruns"] == 0,
            f"no more buffered than alone: {alone['buffered_ms']} ms, now {sa}")
    # Not its resyncs: a PC is sometimes too late for the buffer that is played next, with line-in as well
    t.check(sb["lost"] <= 10, f"follower {sb}")
    for x in t.speakers: x.quit()
    same_waves(t, a, ((b, 0), (c, 0)), 150, 290)


def lowoff(t):
    """Low delay switched off and on again while line-in plays."""
    a, b, c = t.group([20, -15, 6])
    a.tell("low 1")
    a.tell("air 5")
    time.sleep(1)
    a.tell("line 48000")
    time.sleep(8)
    on = json.loads(a.ask("json"))
    t.check(on["direct"] and all(m["direct"] for m in on["members"]), f"it goes directly: {on}")
    a.tell("low 0")
    time.sleep(8)
    off = json.loads(a.ask("json"))
    t.check(not off["direct"] and all(m["state"] == "playing" for m in off["members"]) and a.stats()["buffered_ms"] > 200,
            f"over the router: {off}")
    # They took the answers to their own questions for a sign that the direct way is still open, and so never stopped asking
    t.check(not any(m["direct"] for m in off["members"]), f"nothing is sent directly any more: {off}")
    a.tell("low 1")
    time.sleep(8)
    on = json.loads(a.ask("json"))
    t.check(on["direct"] and all(m["direct"] and m["state"] == "playing" for m in on["members"]), f"directly again: {on}")


def narrow(t, rate=48000):
    """The Wi-Fi to one speaker gets too narrow for the original: it gets coded sound, in time and without a gap. The other
    one does not. Then there is room again."""
    a, b, c = t.group([14, -21, 9], loss=0.3)
    for x in (a, b, c):
        x.tell("wave")
        x.tell("coded 1")
    time.sleep(1)
    a.tell(f"line {rate}")
    coded = lambda: [m["coded"] for m in json.loads(a.ask("json"))["members"]]
    time.sleep(5)
    t.check(coded() == [False, False], "original for both")
    a.tell("narrow 2 1300")
    time.sleep(4)
    t.check(coded() == [True, rate > 48000], f"coded for the one that needs it, at 96 kHz for all: {coded()}")
    before = b.stats()
    time.sleep(12)               # meanwhile it finds out that there is still no room
    after = b.stats()
    t.check(after["lost"] <= before["lost"] and after["resyncs"] <= before["resyncs"] and coded()[0], f"no gaps with it: {before}, {after}")
    a.tell("narrow 2 0")
    for _ in range(80):
        time.sleep(0.5)
        if not any(coded()): break
    if rate == 48000: t.check(coded() == [False, False], "the original again")   # at 96 kHz a PC's own hiccups look like no room
    time.sleep(3)
    end = b.stats()
    t.check(end["lost"] <= after["lost"] and end["resyncs"] <= after["resyncs"], f"no gap there either: {end}")
    t.check(c.stats()["lost"] == 0, f"the other one did not notice: {c.stats()}")
    for x in t.speakers: x.quit()
    same_waves(t, a, ((b, 0), (c, 0)), 100, 200, 1000)   # what is on its way holds up the questions about the time


def narrow96(t):
    """The same at 96 kHz, which needs three times as much."""
    narrow(t, 96000)


def volume(t):
    """The group's volume: the differences stay, lost packets do not matter, who plays something else is left alone."""
    a, b, c = t.group([10, -12, 25], loss=30)
    for x, v in ((a, 60), (b, 50), (c, 40)): x.tell(f"volume {v}")
    time.sleep(6)                # until it has heard that from both

    def levels(wait=1.5):
        time.sleep(wait)
        return [x.stats()["volume"] for x in (a, b, c)]

    def to(v, want, what):
        a.tell(f"all {v}")
        got = levels()
        t.check(got == want, f"{what}: {got}")
    to(70, [70, 60, 50], "louder, while nothing plays")
    a.tell("play 44100 16 push 5 2000 60 1000")
    time.sleep(3)
    to(5, [5, 1, 1], "nearly off")
    to(0, [0, 0, 0], "off")
    to(60, [60, 50, 40], "the differences are back")
    for v in range(60, 81): a.tell(f"all {v}")
    t.check((got := levels()) == [80, 70, 60], f"a slider that moves: {got}")
    j = json.loads(a.ask("json"))
    t.check(j["volume"] == 80 and [m["volume"] for m in j["members"]] == [70, 60], f"it knows them: {j}")
    b.tell("volume 90")          # on that speaker itself
    time.sleep(5)                # it tells once a second, and a third of that gets lost
    t.check(json.loads(a.ask("json"))["volume"] == 90, "the loudest counts")
    to(80, [70, 80, 50], "changed on another speaker before")
    c.tell("limit 45")
    time.sleep(5)
    to(100, [90, 100, 45], "with a limit")
    a.tell("allmute 1")
    time.sleep(1.5)
    t.check(all(x.stats()["muted"] for x in (a, b, c)), "all muted")
    a.tell("allmute 0")
    time.sleep(1.5)
    t.check(not any(x.stats()["muted"] for x in (a, b, c)), "and not any more")
    t.check(a.ask("group 10.77.0.2") == "ok", "speaker 3 leaves")
    to(50, [40, 50, 45], "and keeps its volume")


def take(t):
    """Whoever is played to leads the group from then on, with the volume it was given; but not what only goes on in a pause."""
    a, b, c = t.group([10, -12, 25], loss=10, lead=False)
    for x in (b, c): x.tell("lead")
    for x in (a, b, c): x.tell("volume 70")

    def leads(x, what):
        rest = [y for y in (a, b, c) if y is not x]
        j = json.loads(x.ask("json"))
        t.check([m["state"] for m in j["members"]] == ["playing"] * 2 and all(y.stats()["source"] == "sync" for y in rest)
                and all(not json.loads(y.ask("json"))["members"] for y in rest), f"{what}: {j}, {[y.stats() for y in (a, b, c)]}")
    c.tell("play 44100 16 pull 0 300 90 9000000")
    a.tell("play 44100 16 push 0 1000 60 1000")
    time.sleep(3)
    t.check(a.ask("group 10.77.0.2 10.77.0.3") == "ok", "grouped, while two of them play")
    time.sleep(4)
    leads(a, "it keeps the group that it was given")
    c.tell("all 30")             # its source sets the volume, then plays
    c.tell("play 48000 16 pull 0 300 6 20000000")
    time.sleep(4)
    leads(c, "speaker 3 is played to")
    t.check([x.stats()["volume"] for x in (a, b, c)] == [30] * 3, f"with its volume: {[x.stats()['volume'] for x in (a, b, c)]}")
    time.sleep(4)
    b.tell("play 44100 16 push 0 1000 5 30000000")   # nothing else plays
    time.sleep(3.5)
    leads(b, "then speaker 2")
    c.tell("play 44100 16 pull 0 300 60 40000000")
    time.sleep(3)
    leads(c, "then speaker 3 again")
    a.tell("play 44100 16 pull 0 300 4 50000000")
    time.sleep(1)
    c.tell("back")
    time.sleep(5.5)              # that is over, speaker 3 goes on by itself
    t.check(c.stats()["source"] == "back", f"what was cut off goes on: {c.stats()}")
    t.check(len(json.loads(a.ask("json"))["members"]) == 2, "but only there for now")
    a.tell("play 44100 16 pull 0 300 4 60000000")
    time.sleep(2)
    leads(a, "the next song, a moment later")
    c.tell("back")
    time.sleep(16)
    leads(c, "after a long pause it leads")


def handover(t):
    """The sender goes from one speaker of a group to another and sets the volume: that is the group's, whenever it comes."""
    a, b, c = t.group([10, -12, 25], loss=5)
    for x in (b, c): x.tell("lead")
    here, there = a, c
    here.tell("play 44100 16 pull 0 300 90 9000000")
    time.sleep(3)
    # when the volume comes, and when the old speaker is let go, both after the new one starts to play
    for n, (sets, stops) in enumerate([([-.3], 0), ([.02], .3), ([.15], 1), ([-.2, .1, .4], .8), ([.3], 4), ([1.5], .2)]):
        for x, v in ((here, 60), (b, 50), (there, 40)): x.tell(f"volume {v}")
        time.sleep(1.5)
        plays = [(0, there, f"play 44100 16 pull 0 300 90 {20000000 + n * 5000000}"), (stops, here, "stop")]
        zero = 0
        for at, x, what in sorted(plays + [(at, there, "all 33") for at in sets], key=lambda e: e[0]):
            time.sleep(max(0, at - zero) if at >= 0 else 0)
            x.tell(what)
            zero = at
        time.sleep(3)
        now = [x.stats()["volume"] for x in (here, b, there)]
        t.check(len(json.loads(there.ask("json"))["members"]) == 2, f"round {n}: it leads")
        t.check(now == [33, 23, 13], f"round {n}, volume after {sets} s, old one stops after {stops}: {now}")
        here, there = there, here


def options(t):
    """Low delay and the sleep timer are the group's: another leader has them as well."""
    a, b, c = t.group([10, -12, 25])
    for x in (b, c): x.tell("lead")
    low = lambda: [json.loads(x.ask("json"))["low"] for x in (a, b, c)]
    a.tell("low 1")
    a.tell("sleep 100")
    time.sleep(2)
    t.check(low() == [True] * 3, f"all know about the low delay: {low()}")
    c.tell("play 44100 16 pull 0 300 30 20000000")
    time.sleep(3)
    left = [x.stats()["sleep"] for x in (a, b, c)]
    t.check(len(json.loads(c.ask("json"))["members"]) == 2 and left[:2] == [0, 0] and 90 <= left[2] <= 97, f"the timer goes on with the new leader: {left}")
    c.tell("low 0")
    time.sleep(2)
    t.check(low() == [False] * 3, f"off everywhere: {low()}")


def pair(t):
    """A stereo pair, and the sleep timer's fade for all."""
    a, b, c = t.group([14, -21, 9])
    for x in (a, b, c): x.tell("wave")
    a.tell("channel 1")
    b.tell("channel 2")
    c.tell("channel 3")
    a.tell("usb 48000 20")
    time.sleep(6)
    a.tell("fade 0.25")
    time.sleep(4)
    a.tell("fade 1")
    a.tell("group")              # alone it plays both sides again
    time.sleep(3)
    for x in t.speakers: x.quit()

    def heard(x, hz, i, first, last):
        """Middle amplitude of a frequency on one side, from one tenth of a second to another"""
        with open(x.out + ".wave", "rb") as f:
            data = f.read()
        size, got, begin = 16 + 480 * 4, {}, None
        for o in range(0, len(data) - size + 1, size):
            at, rate = struct.unpack_from("<dd", data, o)
            pcm = array.array("f", data[o + 16:o + size])
            if begin is None and max(map(abs, pcm)) < 0.01: continue
            begin = begin or at
            k = int((at - begin) // 100000)
            if first <= k < last:
                got.setdefault(k, []).extend((2 * pcm[2 * n + i] * cmath.exp(-2j * math.pi * hz * (at + n * 1e6 / rate) / 1e6)) for n in range(240))
        all_ = sorted(abs(sum(v)) / len(v) for v in got.values())
        return all_[len(all_) // 2] if all_ else -1

    def four(x, first, last):
        return [round(heard(x, hz, i, first, last), 2) for i in (0, 1) for hz in (1000, 330)]
    near = lambda got, want: all(abs(g - w) < 0.03 for g, w in zip(got, want))
    for x, what, want in ((a, "left", (.5, 0, .5, 0)), (b, "right", (0, .5, 0, .5)), (c, "both together", (.25, .25, .25, .25))):
        t.check(near(got := four(x, 20, 50), want), f"speaker {x.no} plays {what}: {got}")
        if x is not a:
            t.check(near(got := four(x, 70, 90), [w / 4 for w in want]), f"speaker {x.no} fades as well: {got}")
    t.check(near(got := four(a, 112, 125), (.5, 0, 0, .5)), f"speaker 1 alone plays both: {got}")


TESTS = [airplay, hires, seek, usb, join, restart, resume, unread, vanish, freeze, jam, longjam, delay, low, usblow, lowoff, narrow, narrow96, volume, take, handover, options, pair]


def main():
    names = [a for a in sys.argv[1:] if not a.startswith("-")]
    tmp = tempfile.mkdtemp(prefix="aria-group-")
    exe = build(tmp)
    base = random.randrange(20000, 40000, 100)
    tests = [Test(exe, tmp, f.__name__, base + 100 * i) for i, f in enumerate(TESTS)]
    run = [(f, t) for f, t in zip(TESTS, tests) if not names or f.__name__ in names]

    def one(f, t):
        try:
            f(t)
        except Exception as e:
            t.check(False, f"{type(e).__name__}: {e}")
        finally:
            for s in t.speakers:
                s.p.kill()
                s.log.close()
    awake = shutil.which("caffeinate")   # a Mac that goes to sleep stops all speakers
    awake = awake and subprocess.Popen([awake, "-i", "-w", str(os.getpid())])
    for alone in False, True:   # coding needs the computer, the others mostly wait
        threads = [threading.Thread(target=one, args=ft) for ft in run if (ft[0] in (low, usblow, lowoff, narrow, narrow96)) == alone]
        for th in threads:
            th.start()
            if alone: th.join()
        for th in threads: th.join()
    failed = 0
    for _, t in run:
        print("\n".join(t.lines))
        failed += t.failed
    if "--keep" in sys.argv:
        print("logs in", tmp)
    else:
        shutil.rmtree(tmp)
    print(f"{failed} FAILED" if failed else "all passed")
    return failed != 0


if __name__ == "__main__":
    sys.exit(main())
