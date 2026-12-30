#!/usr/bin/env python3
"""Fake Arias for developing the app: the same HTTP API as firmware/main/control.c, no sound.

    tool/fake_speaker.py                        # three speakers on ports 8081 to 8083
    tool/fake_speaker.py "Living Room=dlna"     # one; what it plays: dlna, airplay, bluetooth, usb or idle
    tool/fake_speaker.py Aria=setup             # a new one without Wi-Fi, for the setup screens
    tool/fake_speaker.py --local                # for tests and the emulator: this computer only

They are announced with mDNS like the real one (needs dns-sd, part of macOS, or avahi-publish
on Linux), so a phone on the same Wi-Fi finds them. The announced names end in "(fake)": a real
speaker would rename itself if a fake took its name. An address to add by hand in the Android
emulator is 10.0.2.2:8081. A new speaker joins any network of its list, unless the password
is "wrong password". Plain Python, nothing to install.
"""

import argparse
import json
import math
import os
import re
import shutil
import signal
import socket
import subprocess
import threading
import time
import unicodedata
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

WEB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../firmware/main/web")
TRACKS = [
    ("First Light", "The Paper Boats", "Harbour Songs", 214),
    ("Überall Regen", "Jonas & Mér", "Städte", 187),
    ("Slow Orbit", "Kite Museum", "A Very Long Album Title That Does Not Fit on One Line", 262),
]
NETWORKS = [("Fake Wi-Fi", -48, True), ("Neighbour", -71, True), ("Café Guest", -80, False)]
TYPES = {"PK": "PK", "PEQ": "PK", "LS": "LS", "LSC": "LS", "LSQ": "LS", "HS": "HS", "HSC": "HS", "HSQ": "HS",
         "LP": "LP", "LPQ": "LP", "HP": "HP", "HPQ": "HP", "NO": "NO"}


class Bad(Exception):
    """An error answer: status code and the text the firmware would send."""

    def __init__(self, text, code=400):
        super().__init__(text)
        self.code = code


def number(text, message):
    try:
        v = float(text)
    except (TypeError, ValueError):
        raise Bad(message)
    if not math.isfinite(v):
        raise Bad(message)
    return v


def parse_band(words):
    """'ON PK Fc 105 Hz Gain -3.5 dB Q 1.41', as parse_band() in eq.c. None = empty slot."""
    if not words or words[0].upper() not in ("ON", "OFF"):
        raise Bad("expected ON or OFF")
    on = words[0].upper() == "ON"
    if len(words) < 2 or words[1].lower() == "none":
        return None
    kind = TYPES.get(words[1].upper())
    if not kind:
        raise Bad("unknown filter type")
    f = g = q = None
    i = 2
    while i < len(words):
        key, value = words[i].lower(), words[i + 1] if i + 1 < len(words) else None
        if key == "fc":
            f, i = number(value, "bad frequency"), i + 3
        elif key == "gain":
            g, i = number(value, "bad gain"), i + 3
        elif key == "q":
            q, i = number(value, "bad Q"), i + 2
        else:
            raise Bad("unsupported filter")
    if f is None:
        raise Bad("no frequency")
    if kind in ("PK", "LS", "HS") and g is None:
        raise Bad("no gain")
    if kind not in ("PK", "LS", "HS"):
        g = 0
    if q is None:
        if kind in ("PK", "NO"):
            raise Bad("no Q")
        q = 0.7071
    if not (20 <= f <= 20000 and abs(g) <= 15 and 0.1 <= q <= (2 if kind in ("LS", "HS") else 20)):
        raise Bad("out of range (20-20000 Hz, +-15 dB, Q 0.1-20, shelves up to Q 2)")
    return {"type": kind, "on": on, "f": f, "g": g, "q": q}


def parse_eq(text):
    eq = {"on": True, "auto": True, "preamp": 0.0, "bands": []}
    found = False
    for n, line in enumerate(text.lstrip("\ufeff").split("\n"), 1):
        key, colon, value = line.strip().partition(":")
        words = value.split()
        try:
            if not colon:
                continue
            if key.upper() == "EQ":
                if not words or words[0].upper() not in ("ON", "OFF"):
                    raise Bad("expected ON or OFF")
                eq["on"] = words[0].upper() == "ON"
            elif key.lower() == "preamp":
                eq["auto"] = bool(words) and words[0].lower().startswith("auto")
                if not eq["auto"]:
                    message = "preamp must be auto or -40 to 0 dB"
                    eq["preamp"] = number(words[0] if words else None, message)
                    if not -40 <= eq["preamp"] <= 0:
                        raise Bad(message)
            elif re.fullmatch(r"filter[ \t\d]*", key.lower()):
                band = parse_band(words)
                if band and len(eq["bands"]) == 10:
                    raise Bad("more than 10 filters")
                if band:
                    eq["bands"].append(band)
            else:
                continue
            found = True
        except Bad as e:
            raise Bad(f"line {n}: {e}")
    if not found:
        raise Bad("no equalizer settings found")
    return eq


SINKS = {"0a0000000001": "Fake Buds", "0a0000000002": "Kitchen Radio", "0a0000000003": "Old Headphones"}
OFF_SINK = "0a0000000003"


def hostname(name):
    """hostname_from() in firmware/main/net.c"""
    plain = unicodedata.normalize("NFD", name.lower()).encode("ascii", "ignore").decode()
    return re.sub(r"[^a-z0-9]+", "-", plain.replace("'", "")).strip("-") or "aria"


class Speaker:
    join_seconds = 3.0
    weak = []
    kind = "fake"                           # added to the announced name
    running = {}                            # by port
    address = ""                            # "" = whatever the computer has

    def __init__(self, name, source, port):
        self.name, self.port = name, port
        self.id = f"02FA4E{port:06X}"
        self.group = []                     # addresses of the speakers that play along
        self.low = False                    # line-in reaches them with a low delay
        self.leader = None                  # (speaker, its address) if this one plays along
        Speaker.running[port] = self
        self.new = source == "setup"        # opened its setup network, has no Wi-Fi yet
        self.source = "idle" if self.new else source
        self.ssid = "" if self.new else "Fake Wi-Fi"
        self.join, self.join_reason, self.join_at, self.joining = "idle", 0, 0, None
        self.lock = threading.Lock()
        self.volume, self.muted, self.chime, self.brightness = 40, False, True, 90
        self.line_in, self.mix, self.optical = True, False, False
        self.auto_bright, self.learned, self.bluetooth, self.pair_until = True, False, self.source == "bluetooth", 0
        self.touch, self.touch_turned, self.display_turned = True, False, False
        self.noise, self.check_until = False, 0
        self.sends, self.here = False, False
        self.search_until, self.found, self.known_sinks = 0, [], []   # headphones: ids, the last used one first
        self.sink, self.calling, self.call_until, self.no_answer = "", "", 0, False
        self.room_volume = None             # headphones have a volume of their own
        self.delay, self.limit, self.channel = 0, 100, "stereo"
        self.eq = {"on": False, "auto": True, "preamp": 0.0, "bands": []}
        self.playing, self.track, self.pos, self.since = self.source != "idle", 0, 30.0, time.time()
        self.started = time.time()
        self.sleep_at = 0                   # 0 = no sleep timer
        self.announced, self.announcing = [], False
        self.saved = "rev 0\n"              # the saved groups (saved_groups.h)

    # -- playback ---------------------------------------------------------------------

    def tick(self):
        """Moves the song along."""
        now = time.time()
        if self.sleep_at and now >= self.sleep_at:
            self.sleep_at, self.playing = 0, False
        if self.playing:
            self.pos += now - self.since
            while self.pos >= TRACKS[self.track][3]:
                self.pos -= TRACKS[self.track][3]
                self.track = (self.track + 1) % len(TRACKS)
        self.since = now

    def bluetooth_tick(self):
        """Headphones are found after a moment and connect after another one; "Old Headphones" are switched off."""
        now = time.time()
        if self.search_until:
            self.found = [i for n, i in enumerate(SINKS) if now > self.search_until - self.join_seconds * (1 - .3 * n)]
            if now >= self.search_until:
                self.search_until = 0
        if self.calling and now >= self.call_until:
            if self.calling == OFF_SINK:
                self.no_answer = True
            else:
                self.sink = self.calling
                self.known_sinks = [self.sink] + [i for i in self.known_sinks if i != self.sink]
                self.room_volume, self.volume = self.volume, min(self.volume, 40)
            self.calling = ""

    def leave_sink(self):
        if self.sink:
            self.sink, self.volume = "", self.room_volume
        self.calling, self.no_answer, self.search_until = "", False, 0

    def bluetooth_state(self, src):
        if not self.bluetooth:
            return "off"
        if not self.sends:
            return "playing" if src == "bluetooth" else "waiting"
        if self.sink:
            return "playing" if self.playing else "connected"
        return "connecting" if self.calling else "searching" if self.search_until else "no answer" if self.no_answer else "waiting"

    def sinks(self):
        self.bluetooth_tick()
        return {"sinks": [{"id": i, "name": SINKS[i], "saved": i in self.known_sinks, "connected": i == self.sink}
                          for i in self.known_sinks + [i for i in self.found if i not in self.known_sinks]]}

    def control(self, cmd, ms):
        if cmd not in ("playpause", "next", "prev", "seek") or (cmd == "seek" and ms < 0):
            raise Bad("cmd=playpause, next, prev or seek")
        if self.source in ("idle", "tcp") or (cmd == "seek" and self.source != "dlna"):
            raise Bad("Not available for this source", 409)
        self.tick()
        if cmd == "playpause":
            self.playing = not self.playing
        elif cmd == "seek":
            self.pos = min(ms / 1000, TRACKS[self.track][3] - 1)
        else:
            self.track = (self.track + (1 if cmd == "next" else -1)) % len(TRACKS)
            self.pos = 0.0
        return {"ok": True}

    def listen(self, port, path):
        """The TCP port for raw sound (tcp_stream.c): keeps what comes in a file and plays in real time."""
        server = socket.create_server(("127.0.0.1", port))
        while True:
            client, _ = server.accept()
            before, self.source, self.playing = self.source, "tcp", True
            print(f"{self.name}: sound comes in", flush=True)
            got, start = 0, 0.0
            with client, open(path, "wb") as out:
                while self.source == "tcp" and (data := client.recv(4096)):
                    out.write(data)
                    got += len(data)
                    start = start or time.time()
                    time.sleep(max(0, got / 176400 - .5 - (time.time() - start)))    # its buffer is full
            self.source = before if self.source == "tcp" else self.source
            print(f"{self.name}: sound ended after {got / 176400:.1f} s", flush=True)

    # -- Wi-Fi ------------------------------------------------------------------------

    def wifi(self, body):
        form = {k: v[0] for k, v in parse_qs(body.decode("utf-8", "replace")).items()}
        ssid, password = form.get("ssid", ""), form.get("password", "")
        if not ssid:
            raise Bad("ssid missing")
        if len(ssid.encode()) > 32:
            raise Bad("Network names are 1-32 bytes")
        if password and not 8 <= len(password.encode()) <= 63:
            raise Bad("Wi-Fi passwords are 8-63 characters")
        self.join, self.join_reason, self.join_at = "trying", 0, time.time() + self.join_seconds
        self.joining = (ssid, password)
        return {"ok": True}

    def join_tick(self):
        if self.join != "trying" or time.time() < self.join_at:
            return
        ssid, password = self.joining
        secure = {n: s for n, _, s in NETWORKS}.get(ssid)
        self.join_reason = 201 if secure is None else 15 if secure and password in ("", "wrong password") else 0
        self.join = "failed" if self.join_reason else "ok"
        if self.join == "ok":
            self.ssid = ssid
            if self.announcing:
                self.announce()

    # -- answers ----------------------------------------------------------------------

    def status(self):
        self.tick()
        self.join_tick()
        self.bluetooth_tick()
        follows = self.follows()
        src = "sync" if follows else "" if self.source == "idle" else self.source
        title, artist, album, seconds = TRACKS[self.track] if src in ("dlna", "airplay", "bluetooth") else ("", "", "", 0)
        dlna, controls = src == "dlna", src not in ("", "sync", "tcp")
        return {
            "name": self.name, "id": self.id, "state": "playing" if src else "idle",
            "source": src, "volume": self.volume, "buffered_ms": 1000 if src else 0,
            "target_ms": 1000 if src else 0, "underruns": 0, "drift_drops": 0, "drift_repeats": 0,
            "bytes_played": 0, "tcp_client": "", "airplay_client": "192.0.2.7" if src == "airplay" else "",
            "airplay_name": "Fake phone" if src == "airplay" else "",
            "airplay": {"packets": 0, "resend_requests": 0, "resent": 0, "lost": 0, "decode_errors": 0},
            "dlna": {"state": ("PLAYING" if self.playing else "PAUSED_PLAYBACK") if dlna else "NO_MEDIA_PRESENT",
                     "format": "flac" if dlna else ""},
            "sync": {"leader": self.leader[1] if self.leader else "", "error_us": 0, "ppm": 0.0, "clock_error_us": 0, "received": 0,
                     "recovered": 0, "lost": 0, "resyncs": 0},
            "group": len(self.group), "group_volume": self.group_volume(), "delay_ms": self.delay,
            "volume_limit": self.limit, "channel": self.channel,
            "track": {"title": title, "artist": artist, "album": album},
            "sample_rate": 48000 if src == "usb" else 44100, "bits": 24 if src == "usb" else 16,
            "kbps": {"usb": 2304, "dlna": 893, "airplay": 911, "bluetooth": 256}.get(src, 0), "heard_ms": 0 if src != "usb" else 34 + 49 if not self.group or self.low else 281,
            "paused": bool(src) and not self.playing, "muted": self.muted,
            "ip": "192.0.2.1" if self.ssid else "", "ssid": self.ssid, "hostname": hostname(self.name),
            "setup_ap": "Aria-Setup-FA4E" if self.new else "", "join": self.join,
            "join_reason": self.join_reason, "rssi": -52 if self.ssid else 0, "uptime_s": int(time.time() - self.started),
            "usb": {"enabled": True, "state": "streaming" if src == "usb" else "idle", "host": "macos" if src == "usb" else ""},
            "sleep_s": math.ceil(max(self.sleep_at - time.time(), 0)) if self.sleep_at else 0,
            "live": {"active": False, "delay_ms": 0.0},
            "linein": {"enabled": self.line_in, "mix": self.mix, "state": "waiting" if self.line_in else "off", "level_db": -80.0, "delay_ms": 0.0},
            "optical": self.optical, "optical_gaps": 0,
            "touch": {"enabled": self.touch, "turned": self.touch_turned},
            "light": {"lux": 42.0, "auto": self.auto_bright, "learned": self.learned},
            "mic": {"on": self.noise, "follow": self.noise, "room_db": -52, "lift_db": 0.0,
                    "check": "" if not self.check_until else "listening" if time.time() < self.check_until else "heard"},
            "bluetooth": {"enabled": self.bluetooth, "sends": self.sends, "state": self.bluetooth_state(src),
                          "pairing_s": math.ceil(max(self.pair_until - time.time(), 0)) if self.bluetooth and not self.sends else 0,
                          "paired": int(self.source == "bluetooth"), "here": self.here, "delay_ms": 150 if self.sink else 0, "gaps": 0,
                          "codec": "AAC" if self.sink or src == "bluetooth" else "", "kbps": 256 if self.sink or src == "bluetooth" else 0, "lost": 0, "note": ""},
            "bluetooth_name": SINKS[self.sink] if self.sink else "Fake phone" if src == "bluetooth" else "",
            "chime": self.chime, "eq": self.eq["on"],
            "display": {"present": True, "brightness": self.brightness, "turned": self.display_turned},
            "control": {"source": src if controls else "", "playing": self.playing and controls,
                        "next": controls, "prev": controls,
                        "seek": dlna, "pos_ms": int(self.pos * 1000) if dlna else 0,
                        "dur_ms": seconds * 1000 if dlna else 0},
            "free_internal": 90000, "free_psram": 4000000,
            "update": {k: v for k, v in self.update().items() if k in ("state", "progress")} | {"newer": self.newer()},
            "version": self.version,
        }

    # -- new firmware (update.c): 4 s of loading, 3 s of a restart, in which it does not answer ---------

    release, release_fails = "", False
    version, updating, auto_update, failed, checked = "1.0.0", 0, True, "", 0

    def newer(self):
        return self.release if self.release and self.release != self.version else ""

    def update(self):
        t = time.time() - self.updating if self.updating else 0
        if t > 7:
            self.updating, self.started, self.playing = 0, time.time(), False
            if self.release_fails:
                self.failed = self.release
            else:
                self.version = self.release
        state = "idle" if not self.updating else "loading" if t < 4 else "restarting"
        return {"id": self.id, "version": self.version, "newest": self.release or self.version, "newer": bool(self.newer()),
                "auto": self.auto_update, "state": state, "progress": int(t * 25) if state == "loading" else 0, "error": "",
                "busy": bool(self.source) and self.playing, "trial": False, "failed": self.failed, "waits": "", "quiet_hour_utc": 22,
                "checked_s": int(time.time() - self.checked) if self.checked else -1,
                "changes": ["Speakers update themselves", "Quieter \"line-in\" & more"] if self.newer() else []}

    def restarts(self):
        return self.update()["state"] == "restarting"

    def set_update(self, query):
        if query.get("auto") in ("0", "1"):
            self.auto_update = query["auto"] == "1"
        elif query.get("cmd") == "check":
            self.checked = time.time()
        elif query.get("cmd") == "install":
            if not self.newer():
                raise Bad("There is nothing newer")
            self.updating = self.updating or time.time()
        else:
            raise Bad("cmd=check, cmd=install or auto=0|1")
        return self.update()

    def set_group(self, body, me):
        """`me`: the address this speaker was asked at. As all fakes share one, theirs has the port as well."""
        members = []
        for word in re.split(r"[ ,;\s]+", body.decode("utf-8", "replace").strip()):
            if not word:
                continue
            if not re.fullmatch(r"(\d{1,3}\.){3}\d{1,3}(:\d+)?", word):
                raise Bad(f"Not an IP address: {word[:40]}")
            if word == me:
                raise Bad(f"{word} is not another speaker on this network")
            if word not in members:
                members.append(word)
        if len(members) > 4:
            raise Bad("A group can have 4 speakers besides this one")
        for address in self.group:
            other = Speaker.at(address)
            if other and other.leader and other.leader[0] is self:
                other.leader = None
        self.group = members
        for address in members:
            if Speaker.at(address):
                Speaker.at(address).leader = (self, me)     # the newest leader wins
                Speaker.at(address).low = self.low
        return self.group_json()

    @classmethod
    def at(cls, address):
        port = address.partition(":")[2]
        return cls.running.get(int(port or 80))

    def follows(self):
        """The leader whose music this one plays now: nothing of its own is on."""
        if self.leader and self.source == "idle" and self.leader[0].source != "idle" and self.leader[0].playing:
            return self.leader[0]
        return None

    def group_volume(self, to=None):
        """Of the loudest; the others keep their distance. Unlike the firmware it forgets that at the ends."""
        all_ = [self] + [o for o in map(Speaker.at, self.group) if o and o.source == "idle"]
        top = max(s.volume for s in all_)
        for s in all_ if to is not None else []:
            v = 0 if not to else to if not top else 0 if not s.volume else max(s.volume + to - top, 1)
            s.volume = min(v, s.limit)
        return max(s.volume for s in all_)

    def group_json(self):
        members = []
        for address in self.group:
            other = Speaker.at(address)
            state = "away" if not other else "playing" if other.follows() is self else "ready"
            on = state == "playing"
            members.append({"address": address, "id": other.id if other else "", "state": state,
                            "error_us": 12 if on else 0, "buffered_ms": 200 if on else 0, "recovered": 0, "lost": 0,
                            "coded": on and self.source != "idle" and other.name in self.weak, "volume": other.volume if other else -1})
        return {"id": self.id, "max": 4, "low": self.low, "volume": self.group_volume(), "muted": self.muted,
                "direct": self.low and bool(members) and all(m["state"] != "away" for m in members), "members": members}

    def save_groups(self, body):
        """saved_groups_set(): a list with a higher number wins, with the same number the greater text."""
        text = body.decode("utf-8", "replace")
        line = r"[^\t\n\x00-\x1f\x7f]+\t[0-9A-F]{12}(?: [0-9A-F]{12})*\n"
        if len(body) >= 2048 or not re.fullmatch(rf"rev \d{{1,10}}\n(?:{line})*", text) or \
                any(len(x.split("\t")[0].encode()) > 48 for x in text.split("\n")):
            raise Bad("This is not a list of groups, or it is too long")
        order = lambda t: (int(t[4:t.index("\n")]), t.encode())
        if order(text) < order(self.saved):
            raise Bad(self.saved, 409)
        self.saved = text
        return text

    @classmethod
    def everybody(cls, me):
        """/api/speakers. `me` as in set_group()."""
        host = me.partition(":")[0]
        return [{"id": s.id, "name": s.name, "address": f"{host}:{s.port}"} for s in cls.running.values() if s.ssid]

    def eq_json(self):
        e = self.eq
        boost = max([b["g"] for b in e["bands"] if b["on"]] + [0])   # the firmware uses the summed curve
        active = (-boost if e["auto"] else e["preamp"]) if e["on"] else 0
        return {**e, "active_preamp": active, "clipped": 0, "load": 3.0 * len(e["bands"])}

    def rename(self, body):
        name = body.rstrip(b"\r\n").strip(b" ")
        if not 1 <= len(body) <= 96:
            raise Bad("name must be 1-48 bytes")
        if not 1 <= len(name) <= 48 or any(c < 32 or c == 127 for c in name):
            raise Bad("name must be 1-48 bytes without control characters")
        self.name = name.decode("utf-8", "replace")
        if self.announcing:
            self.announce()
        return {"name": self.name}

    # -- mDNS -------------------------------------------------------------------------

    def announce(self):
        self.hush()
        self.announcing = True
        if not self.ssid:
            return
        name = f"{self.name} ({self.kind})"
        aria = [("format", "s16le"), ("channels", "2"), ("rate", "44100"), ("id", self.id)]
        for kind, port, txt in (("_aria._tcp", 7777, aria), ("_http._tcp", self.port, [])):
            txt = [f"{k}={v}" for k, v in txt]
            if shutil.which("dns-sd") and self.address:   # one of several of this computer
                cmd = ["dns-sd", "-P", name, kind, "local", str(port), f"aria-{self.id}.local", self.address, *txt]
            elif shutil.which("dns-sd"):
                cmd = ["dns-sd", "-R", name, kind, "local", str(port), *txt]
            elif shutil.which("avahi-publish"):
                cmd = ["avahi-publish", "-s", name, kind, str(port), *txt]
            else:
                print("No dns-sd or avahi-publish: add the speakers by address")
                return
            self.announced.append(subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))

    def hush(self):
        for p in self.announced:
            p.terminate()
            p.wait()
        self.announced = []


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    speaker = None

    def answer(self, code, body, kind):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        if re.match(r"http://([^:/]+\.local|localhost|127\.|10\.|192\.168\.)", self.headers.get("Origin") or ""):
            self.send_header("Access-Control-Allow-Origin", self.headers["Origin"])
        self.end_headers()
        self.wfile.write(body)

    def handle_request(self):
        s, url = self.speaker, urlsplit(self.path)
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        query = {k: v[0] for k, v in parse_qs(url.query).items()}
        if s.restarts():
            self.close_connection = True
            return

        def integer(key, default=-1):
            m = re.match(r"\s*[+-]?\d+", query.get(key, ""))   # like atoi()
            return int(m.group()) if m else (0 if key in query else default)

        def volume():
            if integer("level") >= 0:
                s.volume = min(integer("level"), s.limit)
            return {"volume": s.volume}

        def mute():
            if integer("on") >= 0:
                s.muted = integer("on") != 0
            return {"muted": s.muted}

        def chime():
            if integer("on") < 0:
                raise Bad("on=0 or on=1")
            s.chime = integer("on") != 0
            return {"chime": s.chime}

        def limit():
            if not 10 <= integer("volume") <= 100:
                raise Bad("volume=10 to 100")
            s.limit = integer("volume")
            s.volume = min(s.volume, s.limit)
            return {"volume_limit": s.limit}

        def channel():
            if query.get("play") not in ("stereo", "left", "right", "mono"):
                raise Bad("play=stereo, left, right or mono")
            s.channel = query["play"]
            return {"channel": s.channel}

        def group():
            if integer("volume") >= 0 or integer("mute") >= 0:
                if integer("volume") >= 0:
                    s.group_volume(min(integer("volume"), 100))
                for o in [s, *map(Speaker.at, s.group)] if integer("mute") >= 0 else []:
                    if o:
                        o.muted = integer("mute") > 0
                return s.group_json()
            if integer("low", -1) < 0:
                return s.set_group(body, self.headers["Host"])
            for o in [s, *map(Speaker.at, s.group)]:         # it is the group's, whoever leads
                if o:
                    o.low = integer("low") > 0
            return s.group_json()

        def linein():
            if integer("on") < 0 and integer("mix") < 0:
                raise Bad("on or mix = 0 or 1")
            if integer("on") >= 0:
                s.line_in = integer("on") != 0
            if integer("mix") >= 0:
                s.mix = integer("mix") != 0
            return {"enabled": s.line_in, "mix": s.mix}

        def optical():
            if integer("on") < 0:
                raise Bad("on=0 or on=1")
            s.optical = integer("on") != 0
            return {"enabled": s.optical}

        def touch():
            if integer("on") < 0 and integer("turned") < 0:
                raise Bad("on=0 or on=1")
            if integer("turned") >= 0:
                s.touch_turned = integer("turned") != 0
            if integer("on") >= 0:
                s.touch = integer("on") != 0
            return {"touch": s.touch, "turned": s.touch_turned}

        def touch_state():
            gpios = [8, 7, 2, 1] if s.touch_turned else [1, 2, 7, 8]
            return {"on": s.touch, "dry": False, "row": True, "turned": s.touch_turned, "down": False, "x": 0, "y": 0, "gesture": "", "count": 0,
                    "pads": [{"gpio": g, "x": (i - 1.5) * 11, "y": 0, "value": 0, "base": 0, "noise": 0, "threshold": 0, "strength": 0}
                             for i, g in enumerate(gpios)]}

        def bluetooth():
            sink = query.get("connect", "")
            if sink and sink != "none" and not re.fullmatch(r"[0-9a-fA-F]{12}", sink):
                raise Bad("connect = an id from GET /api/bluetooth, or none")
            if max(integer(k) for k in ("on", "pair", "sends", "here")) < 0 and integer("forget") != 1 and integer("search") != 1 and not sink:
                raise Bad("on, sends, pair or here = 0 or 1, search=1, connect=<id>, or forget=1")

            def direction(sends):
                if not sends:
                    s.leave_sink()
                elif s.source == "bluetooth":
                    s.source, s.playing = "idle", False     # the phone is cut off
                s.sends = sends

            if integer("sends") >= 0:
                direction(integer("sends") != 0)
            if integer("here") >= 0:
                s.here = integer("here") != 0
            if integer("on") >= 0:
                if integer("on") and not s.bluetooth and not s.sends:
                    s.pair_until = time.time() + 180    # nothing is paired yet
                s.bluetooth = integer("on") != 0
                if not s.bluetooth:
                    s.leave_sink()
            if integer("forget") == 1:
                s.leave_sink()
                s.known_sinks, s.found = [], []
            if integer("search") == 1:
                direction(True)
                s.bluetooth, s.found, s.search_until = True, [], time.time() + s.join_seconds
            if sink == "none":
                direction(False)
                s.pair_until = 0
            elif sink:
                direction(True)
                s.leave_sink()
                s.bluetooth, s.calling, s.call_until = True, sink.lower(), time.time() + s.join_seconds / 2
            if integer("pair") == 1:
                direction(False)
                s.bluetooth, s.pair_until = True, time.time() + 180
            elif integer("pair") == 0:
                s.pair_until = 0
            return {"ok": True}

        def mic():
            if integer("follow") < 0 and integer("check") != 1:
                raise Bad("follow = 0 or 1, or check=1")
            if integer("follow") >= 0:
                s.noise = integer("follow") != 0
            if integer("check") == 1:
                if s.source != "idle" and s.playing:
                    raise Bad("Only while nothing plays here", 409)
                s.check_until = time.time() + s.join_seconds
            return {"ok": True}

        def delay():
            if not 0 <= integer("ms") <= 500:
                raise Bad("ms=0 to 500")
            s.delay = integer("ms")
            return {"delay_ms": s.delay}

        def display():
            if integer("forget") == 1:
                s.learned = False
                return {"forgotten": True}
            if integer("turned") >= 0:
                s.display_turned = integer("turned") != 0
                return {"turned": s.display_turned}
            if integer("auto") >= 0:
                s.auto_bright = integer("auto") != 0
                return {"auto": s.auto_bright}
            if not 1 <= integer("brightness") <= 100:
                raise Bad("brightness=1 to 100")
            s.brightness = integer("brightness")
            s.learned = s.learned or s.auto_bright
            return {"brightness": s.brightness}

        def sleep():
            if not 0 <= integer("minutes") <= 600:
                raise Bad("minutes=0 to 600")
            s.sleep_at = time.time() + 60 * integer("minutes") if integer("minutes") else 0
            return {"sleep_s": 60 * integer("minutes")}

        def tone():
            if not (20 <= integer("freq", 440) <= 20000 and 1 <= integer("ms", 1000) <= 10000):
                raise Bad("freq 20-20000, ms 1-10000")
            return "ok"

        def reboot():
            s.started, s.sleep_at, s.playing, s.muted = time.time(), 0, False, False
            return "restarting"

        def set_eq():
            if not 1 <= len(body) <= 4095:
                raise Bad("settings must be 1-4095 bytes of text")
            s.eq = parse_eq(body.decode("utf-8", "replace"))
            return s.eq_json()

        routes = {
            ("GET", "/status"): s.status, ("GET", "/volume"): volume, ("GET", "/mute"): mute,
            ("GET", "/name"): lambda: {"name": s.name}, ("POST", "/name"): lambda: s.rename(body),
            ("GET", "/api/eq"): s.eq_json, ("POST", "/api/eq"): set_eq,
            ("GET", "/api/group"): s.group_json, ("POST", "/api/group"): group,
            ("POST", "/api/sleep"): sleep, ("GET", "/tone"): tone, ("POST", "/api/reboot"): reboot,
            ("POST", "/api/linein"): linein, ("POST", "/api/optical"): optical, ("POST", "/api/delay"): delay,
            ("POST", "/api/limit"): limit, ("POST", "/api/channel"): channel,
            ("GET", "/api/touch"): touch_state, ("POST", "/api/touch"): touch,
            ("GET", "/api/bluetooth"): s.sinks, ("POST", "/api/bluetooth"): bluetooth, ("POST", "/api/mic"): mic,
            ("POST", "/api/chime"): chime, ("POST", "/api/display"): display,
            ("POST", "/api/wifi"): lambda: s.wifi(body),
            ("GET", "/api/wifi/scan"): lambda: [{"ssid": n, "rssi": r, "secure": x} for n, r, x in NETWORKS],
            ("GET", "/api/speakers"): lambda: s.everybody(self.headers["Host"]),
            ("GET", "/api/groups"): lambda: s.saved, ("POST", "/api/groups"): lambda: s.save_groups(body),
            ("GET", "/api/update"): s.update, ("POST", "/api/update"): lambda: s.set_update(query),
            ("POST", "/api/control"): lambda: s.control(query.get("cmd", ""), integer("ms")),
        }
        page = {"/": "all.html" if s.ssid else "index.html", "/speaker": "index.html", "/touch": "touch.html", "/icon.svg": "icon.svg"}.get(url.path)
        if page and self.command == "GET":
            with open(os.path.join(WEB, page), "rb") as f:
                return self.answer(200, f.read(), "image/svg+xml" if page.endswith("svg") else "text/html; charset=utf-8")
        try:
            route = routes.get((self.command, url.path))
            if not route:
                raise Bad("not found", 404)
            with s.lock:
                out = route()
            if url.path == "/api/groups":
                self.answer(200, out.encode(), "text/plain; charset=utf-8")
            else:
                self.answer(200, json.dumps(out, ensure_ascii=False).encode(), "application/json")
        except Bad as e:
            self.answer(e.code, str(e).encode(), "text/html")   # the type the firmware sends

    do_GET = do_POST = handle_request

    def log_message(self, fmt, *args):
        if "/status" not in self.path:
            print(f"{self.speaker.name}: {self.command} {self.path}", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("speakers", nargs="*", metavar="name=plays",
                    default=["Living Room=dlna", "Kitchen=idle", "Bedroom=airplay"])
    ap.add_argument("--port", type=int, default=8081, help="port of the first speaker (0 = any free)")
    ap.add_argument("--local", action="store_true", help="only reachable from this computer, no mDNS")
    ap.add_argument("--join-seconds", type=float, default=3, help="how long joining a Wi-Fi network takes")
    ap.add_argument("--update", metavar="X.Y.Z", default="", help="there is this new firmware; the speakers have 1.0.0")
    ap.add_argument("--update-fails", action="store_true", help="it does not work, and they go back")
    ap.add_argument("--weak", metavar="NAME", action="append", default=[], help="the Wi-Fi to this one is weak: in a group it gets compressed sound")
    ap.add_argument("--stream", metavar="FILE", help="the first speaker takes raw sound on TCP 7777 and writes it to this file")
    args = ap.parse_args()
    Speaker.join_seconds = args.join_seconds
    Speaker.weak = args.weak
    Speaker.release, Speaker.release_fails = args.update, args.update_fails
    signal.signal(signal.SIGTERM, signal.default_int_handler)   # so that the announcements end too
    running = []
    for i, text in enumerate(args.speakers):
        name, _, source = text.partition("=")
        source = source or "idle"
        if source not in ("dlna", "airplay", "bluetooth", "usb", "idle", "setup"):
            ap.error(f"{source}: can be dlna, airplay, bluetooth, usb, idle or setup")
        handler = type("Handler", (Handler,), {})
        server = ThreadingHTTPServer(("127.0.0.1" if args.local else "", args.port + i if args.port else 0), handler)
        server.daemon_threads = True
        port = server.server_address[1]
        handler.speaker = Speaker(name, source, port)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        if not args.local:
            handler.speaker.announce()
        running.append(handler.speaker)
        if args.stream and i == 0:
            threading.Thread(target=handler.speaker.listen, args=(7777, args.stream), daemon=True).start()
        print(f"{name} ({source}) on port {port}", flush=True)
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        pass
    finally:
        for s in running:
            s.hush()


if __name__ == "__main__":
    main()
