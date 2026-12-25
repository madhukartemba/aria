#!/usr/bin/env python3
"""Makes this Mac an Aria that plays along: for trying groups with one real speaker.

    firmware/test/mac_speaker.py                 # until Ctrl-C; needs Xcode's command line tools
    firmware/test/mac_speaker.py 192.168.0.60 192.168.0.61     # two, at these addresses

The app finds it as "Mac (simulated)". Tick it under "Play together" of a real Aria, and the Mac
plays what that one plays, in time, on its built-in speakers. It runs the firmware's own audio.c,
sync.c and group.c. It has no sources of its own, and its equalizer does nothing. --trim shifts it
if it is heard early or late.

Every speaker needs an IP address of its own, as a group is made of these. The Mac gets another one
with `sudo ifconfig en0 alias 192.168.0.61 255.255.255.255` (one that nobody has!) until it restarts
or `sudo ifconfig en0 -alias 192.168.0.61`. All of them are heard mixed.
In its /status, `lost` with as many `late` means that the network held packets up.
"""
import argparse, json, os, signal, subprocess, sys, tempfile, threading, time
from http.server import ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path += [HERE, os.path.join(HERE, "..", "..", "app", "tool")]
import fake_speaker, group_test

NUMBER = 77                                       # the first one's ID is 000000000077


class MacSpeaker(fake_speaker.Speaker):
    kind = "simulated"

    def __init__(self, name, number, address, exe, log):
        super().__init__(name, "idle", 80)
        self.id, self.address, self.talk = f"0000000000{number}", address, threading.Lock()
        env = {**os.environ, "ARIA_SIM_ADDRESS": address} if address else None
        self.sim = subprocess.Popen([exe, str(number), "0", "0", "0", "0", "-"], stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=log, text=True, env=env)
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
    ap.add_argument("address", nargs="*", help="a speaker for each of these addresses of this Mac")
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
        speakers = []

        class Handler(fake_speaker.Handler):
            @property
            def speaker(self):   # the one whose address was called
                here = self.connection.getsockname()[0]
                return next((s for s in speakers if s.address == here), speakers[0])

        # Port 80, as the app then knows each by its bare address, which is what a real leader takes.
        # macOS gives it to everybody, but only for all addresses at once.
        try:
            server = ThreadingHTTPServer(("", 80), Handler)
        except OSError as e:
            sys.exit(f"Port 80: {e.strerror}. Is it running already, or is there another web server?")
        server.daemon_threads = True
        with open(args.log, "w") if args.log else tempfile.TemporaryFile("w") as log:
            try:
                for i, address in enumerate(args.address or [""]):
                    s = MacSpeaker(f"{args.name} {i + 1}" if i else args.name, NUMBER + i, address, exe, log)
                    speakers.append(s)
                    s.volume, s.muted = max(0, min(args.volume, 100)), args.muted
                    if not args.no_mdns:
                        s.announce()
                    print(f'"{s.name} (simulated)" is ready{" at " + address if address else ""}.', flush=True)
                threading.Thread(target=server.serve_forever, daemon=True).start()
                subprocess.Popen(["caffeinate", "-i", "-w", str(os.getpid())])
                print("Ctrl-C ends it.", flush=True)
                while all(s.sim.poll() is None for s in speakers):
                    time.sleep(0.5)
                sys.exit("A simulation ended; --log shows why.")
            except KeyboardInterrupt:
                pass
            finally:
                for s in speakers:
                    s.hush()
                    s.sim.terminate()


if __name__ == "__main__":
    main()
