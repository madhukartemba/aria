#!/usr/bin/env python3
"""Makes this Mac an Aria that plays along: for trying groups with one real speaker.

    firmware/test/mac_speaker.py                 # until Ctrl-C; needs Xcode's command line tools

The app finds it as "Mac (simulated)". Tick it under "Play together" of a real Aria, and the Mac
plays what that one plays, in time, on its built-in speakers. It runs the firmware's own audio.c,
sync.c and group.c. It has no sources of its own, and its equalizer does nothing. One Mac is one
speaker, since a group is made of IP addresses. --trim shifts it if it is heard early or late.
In its /status, `lost` with as many `late` means that the network held packets up.
"""
import argparse, json, os, signal, subprocess, sys, tempfile, threading
from http.server import ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path += [HERE, os.path.join(HERE, "..", "..", "app", "tool")]
import fake_speaker, group_test

NUMBER = 77                                       # its ID is 000000000077


class MacSpeaker(fake_speaker.Speaker):
    kind = "simulated"

    def __init__(self, name, port, exe, log):
        super().__init__(name, "idle", port)
        self.id, self.talk = f"0000000000{NUMBER}", threading.Lock()
        self.sim = subprocess.Popen([exe, str(NUMBER), "0", "0", "0", "0", "-"], stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=log, text=True)
        self.tell("lead")

    def tell(self, line, answers=False):
        with self.talk:
            self.sim.stdin.write(line + "\n")
            self.sim.stdin.flush()
            return self.sim.stdout.readline().strip() if answers else None

    def __setattr__(self, key, value):
        super().__setattr__(key, value)
        if key in ("volume", "muted") and hasattr(self, "sim"):
            self.tell(f"{'volume' if key == 'volume' else 'mute'} {int(value)}")

    def status(self):
        s, now = super().status(), json.loads(self.tell("stats", True))
        s["sync"].update({k: now[k] for k in ("leader", "error_us", "received", "recovered", "lost", "late", "resyncs")})
        s.update({k: now[k] for k in ("state", "source", "buffered_ms", "target_ms", "underruns", "bits")})
        s.update(group=len(self.group_json()["members"]), sample_rate=now["rate"], version="simulated on a Mac",
                 display={"present": False, "brightness": 0})
        return s

    def group_json(self):
        return json.loads(self.tell("json", True))

    def set_group(self, body, me):
        error = self.tell("group " + " ".join(body.decode("utf-8", "replace").split()), True)
        if error != "ok":
            raise fake_speaker.Bad(error)
        return self.group_json()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--name", default="Mac")
    ap.add_argument("--volume", type=int, default=50, help="0 to 100, half a dB each; the Mac's own volume counts too")
    ap.add_argument("--muted", action="store_true")
    ap.add_argument("--trim", type=float, default=0, help="play this many ms later (negative: earlier)")
    ap.add_argument("--no-mdns", action="store_true", help="do not announce it")
    ap.add_argument("--log", help="file for the firmware's messages")
    args = ap.parse_args()
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    with tempfile.TemporaryDirectory() as tmp:
        exe = group_test.build(tmp, "-DSIM_MAC_OUT", f"-DSIM_TRIM_US={args.trim * 1000:.0f}", os.path.join(HERE, "mac_out.c"),
                               "-framework", "AudioToolbox", "-framework", "CoreAudio")
        # Port 80, as the app then knows it by its bare address, which is what a real leader takes.
        handler = type("Handler", (fake_speaker.Handler,), {})
        try:
            server = ThreadingHTTPServer(("", 80), handler)
        except OSError as e:
            sys.exit(f"Port 80: {e.strerror}. Is it running already, or is there another web server?")
        server.daemon_threads = True
        with open(args.log, "w") if args.log else tempfile.TemporaryFile("w") as log:
            s = handler.speaker = MacSpeaker(args.name, 80, exe, log)
            s.volume, s.muted = max(0, min(args.volume, 100)), args.muted
            threading.Thread(target=server.serve_forever, daemon=True).start()
            awake = subprocess.Popen(["caffeinate", "-i", "-w", str(os.getpid())])
            if not args.no_mdns:
                s.announce()
            print(f'"{args.name} (simulated)" is ready. Ctrl-C ends it.', flush=True)
            try:
                sys.exit(f"The simulation ended ({s.sim.wait()}).")
            except KeyboardInterrupt:
                pass
            finally:
                s.hush()
                awake.terminate()
                s.sim.terminate()


if __name__ == "__main__":
    main()
