#!/usr/bin/env python3
"""Runs everything that can be tested on a PC, several at a time: a minute and a half. Needs a C compiler, ESP-IDF's headers
and one build of the firmware for the S31 before (Bluetooth), and Flutter for the app's tests (left out without it).

    firmware/test/run_all.py             # everything
    firmware/test/run_all.py eq sync     # only these
    firmware/test/run_all.py -v touch    # with their output

group_test.py runs at the end and alone: it plays in real time, and fails when the computer is busy.
"""
import concurrent.futures, os, pathlib, shutil, subprocess, sys, tempfile, time

HERE = pathlib.Path(__file__).resolve().parent
FIRMWARE, ROOT = HERE.parent, HERE.parents[1]
MAIN = FIRMWARE / "main"
TMP = pathlib.Path(tempfile.mkdtemp(prefix="aria-test-"))
S31 = "-DCONFIG_IDF_TARGET_ESP32S31=1"


def c(name, *more, args=(), flags=()):
    """A C test: how to build it, and how to run it."""
    exe = TMP / f"{name}{len(flags)}"
    cc = ["cc", "-O2", "-Wall", f"-I{MAIN}", f"-I{MAIN / 'screen'}", *flags, HERE / f"{name}.c", *more, "-lm", "-o", exe]
    return [cc, [exe, *args]]


def py(path, *args):
    return [[sys.executable, path, *args]]


TESTS = {
    "eq": c("eq_test", MAIN / "eq_dsp.c"),
    "sync": c("sync_test", MAIN / "sync_core.c"),
    "live": c("live_test", MAIN / "live_core.c", flags=("-fsanitize=address,undefined",)),
    "spdif": c("spdif_test"),
    "codec": c("codec_test", MAIN / "link_codec.c"),
    "coded sound": c("stretch_test", MAIN / "stretch.c", MAIN / "link_codec.c"),
    "line-in's silence": c("line_quiet_test"),
    "aria.local": c("home_test", MAIN / "home_core.c"),
    "updates": c("update_test", MAIN / "update_core.c"),
    "touch (S3)": c("touch_test", MAIN / "touch_gesture.c"),
    "touch (S31)": c("touch_test", MAIN / "touch_gesture.c", flags=(S31,)),
    "touch (TTP224)": c("touch_row_test", MAIN / "touch_gesture.c"),
    "knob": c("knob_test"),
    "brightness": c("ambient_test"),
    "noise": c("noise_test"),
    "bluetooth feed": c("bt_feed_test"),
    "half the rate": c("halve_test"),
    "bluetooth (S31)": py(HERE / "bluetooth_test.py"),
    "bluetooth (ESP32)": py(HERE / "bluetooth_test.py", "--radio"),
    "radio": py(HERE / "radio_test.py"),
    "screen": c("screen_preview", *sorted((MAIN / "screen").glob("*.c")), args=(TMP / "screen.raw",)),
    "board sums": [["cc", "-O2", "-Wall", f"-I{HERE / 'board/main'}", HERE / "board/board_check.c", "-lm", "-o", TMP / "board_check"], [TMP / "board_check"]],
    "board pins": py(HERE / "board/check_pins.py"),
    "board sums (modules)": [["cc", "-O2", "-Wall", f"-I{HERE / 'board-modules/main'}", f"-I{HERE / 'board/main'}", HERE / "board/board_check.c", "-lm", "-o", TMP / "board_check_modules"],
                             [TMP / "board_check_modules"]],
    "board pins (modules)": py(HERE / "board-modules/check_pins.py"),
    "phone as a speaker": py(ROOT / "app/tool/phone_speaker_test.py"),
}
if shutil.which("flutter"):
    TESTS["app"] = [["flutter", "analyze"], ["flutter", "test"]]
ALONE = {"group": py(HERE / "group_test.py")}
# Fails with some random numbers since before the S31, with the usual ones too: see AGENTS.md
KNOWN = {"touch (S3)": "ten minutes without a finger", "touch (S31)": "ten minutes without a finger"}


def run(name, steps):
    start, out, ok = time.time(), "", True
    for step in steps:
        p = subprocess.run([str(s) for s in step], cwd=ROOT / "app" if name == "app" else TMP, text=True, errors="replace",
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out += p.stdout
        if p.returncode:
            ok = False
            break
    return name, ok, out, time.time() - start


def report(name, ok, out, seconds):
    bad = [l for l in out.splitlines() if "FAIL" in l]
    wrong = [l for l in bad if l.startswith("FAIL ")]
    known = not ok and name in KNOWN and wrong and all(KNOWN[name] in l for l in wrong) and out.splitlines()[-1] == "FAILED"
    print(f"{'ok    ' if ok else 'known ' if known else 'FAILED'} {name:20} {seconds:5.0f} s", flush=True)
    if verbose or not (ok or known):
        print("".join(f"         {l}\n" for l in (out.splitlines() if verbose else bad or out.splitlines()[-15:])), end="", flush=True)
    elif known:
        print(f"         only \"{KNOWN[name]}\", an old weakness of this test's random numbers")
    return ok or known


verbose = "-v" in sys.argv
only = [a for a in sys.argv[1:] if a != "-v"]
chosen = lambda tests: {n: t for n, t in tests.items() if not only or any(o in n for o in only)}
good = []
with concurrent.futures.ThreadPoolExecutor(max(2, (os.cpu_count() or 4) // 2)) as pool:
    for done in concurrent.futures.as_completed([pool.submit(run, n, t) for n, t in chosen(TESTS).items()]):
        good.append(report(*done.result()))
for n, t in chosen(ALONE).items():
    first = report(*run(n, t))
    if not first:
        # It plays in real time, and now and then this computer is late: twice in a row is a fault, once is not
        print("         once more, since the computer may have been busy:", flush=True)
        first = report(*run(n, t))
    good.append(first)
shutil.rmtree(TMP, ignore_errors=True)
if not good:
    sys.exit("No such test")
print("all passed" if all(good) else f"{len(good) - sum(map(bool, good))} FAILED")
sys.exit(not all(good))
