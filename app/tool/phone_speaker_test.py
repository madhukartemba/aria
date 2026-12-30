#!/usr/bin/env python3
"""Tests this phone as a speaker (android/app/src/main/cpp/phone_speaker.c with the firmware's
sync.c) on a PC: a made-up phone, whose clock is off, plays what a made-up leader sends.

    app/tool/phone_speaker_test.py          # ten seconds; needs a C compiler

The leader sends clicks. Checked is when each would be heard, and that nothing else is.
"""
import array, ctypes, os, random, socket, struct, subprocess, sys, tempfile, threading, time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
CPP = os.path.join(HERE, "..", "android", "app", "src", "main", "cpp")
MAIN = os.path.join(HERE, "..", "..", "firmware", "main")
PORT = 17778          # and the next ones: not the real one, where a real Aria may be sending

AAUDIO = """#pragma once
#include <stdint.h>
#include <time.h>
typedef struct AAudioStream AAudioStream;
typedef struct AAudioStreamBuilder AAudioStreamBuilder;
typedef int32_t aaudio_result_t, aaudio_data_callback_result_t;
enum { AAUDIO_OK, AAUDIO_CALLBACK_RESULT_CONTINUE = 0, AAUDIO_FORMAT_PCM_FLOAT = 2, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY = 12 };
typedef aaudio_data_callback_result_t (*data_cb)(AAudioStream *, void *, void *, int32_t);
typedef void (*error_cb)(AAudioStream *, void *, aaudio_result_t);
aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **);
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder *, data_cb, void *);
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *, AAudioStream **);
#define AAudioStreamBuilder_setDeviceId(b, v) ((void)(v))
#define AAudioStreamBuilder_setFormat(b, v)
#define AAudioStreamBuilder_setChannelCount(b, v)
#define AAudioStreamBuilder_setPerformanceMode(b, v)
#define AAudioStreamBuilder_setErrorCallback(b, f, u) ((void)(f))
#define AAudioStreamBuilder_delete(b)
#define AAudio_convertResultToText(r) "?"
#define AAudioStream_getFramesPerBurst(s) 192
#define AAudioStream_setBufferSizeInFrames(s, n) ((void)(n))
#define AAudioStream_getBufferSizeInFrames(s) 0
#define AAudioStream_getDeviceId(s) 0
#define AAudioStream_getXRunCount(s) 0
int32_t AAudioStream_getSampleRate(AAudioStream *);
int64_t AAudioStream_getFramesWritten(AAudioStream *);
int64_t AAudioStream_getFramesRead(AAudioStream *);
aaudio_result_t AAudioStream_getTimestamp(AAudioStream *, clockid_t, int64_t *, int64_t *);
aaudio_result_t AAudioStream_requestStart(AAudioStream *);
#define AAudioStream_requestStop(s)
#define AAudioStream_close(s) (g.open = 0)
"""

# A phone: 48 kHz as its own clock sees it, `ppm` off; `latency` ms from the callback to the ear.
PHONE = """
#include <aaudio/AAudio.h>
struct AAudioStream { int open; data_cb cb; double t0; int64_t written; } g;
#include "%s/phone_speaker.c"
static double g_ppm, g_latency; static FILE *g_file;
static double real_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static double rate(void) { return 48000 * (1 + g_ppm * 1e-6); }
aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **b) { *b = NULL; return 0; }
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder *b, data_cb f, void *u) { g.cb = f; }
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *b, AAudioStream **s) { *s = &g; return 0; }
int32_t AAudioStream_getSampleRate(AAudioStream *s) { return 48000; }
int64_t AAudioStream_getFramesWritten(AAudioStream *s) { return g.written; }
int64_t AAudioStream_getFramesRead(AAudioStream *s) { return g.written; }
static double heard(int64_t frame) { return g.t0 + frame * 1e6 / rate() + g_latency * 1000; }
aaudio_result_t AAudioStream_getTimestamp(AAudioStream *s, clockid_t c, int64_t *frame, int64_t *ns) {
    if (g.written < 960) return -1;
    *frame = g.written - (int64_t)(g_latency * 48);
    *ns = (int64_t)((heard(*frame) + rand() %% 200 - 100) * 1000);      // 0.1 ms off, as real ones
    return 0;
}
static void *dac(void *arg) {
    float out[192 * 2];
    while (g.open) {
        double wait = g.t0 + g.written * 1e6 / rate() - real_us();
        if (wait > 0) usleep((useconds_t)wait);
        double at = heard(g.written);
        g.cb(&g, NULL, out, 192);
        for (int i = 0; i < 192; i++) if (out[2 * i] > 0.02f || out[2 * i] < -0.02f || out[2 * i + 1] != out[2 * i])
            fprintf(g_file, "%%.1f %%.5f %%.5f\\n", at + i * 1e6 / rate(), out[2 * i], out[2 * i + 1]);
        g.written += 192;
    }
    return NULL;
}
aaudio_result_t AAudioStream_requestStart(AAudioStream *s) {
    pthread_t t; g.open = 1; g.written = 0; g.t0 = real_us() + 5000;
    return pthread_create(&t, NULL, dac, NULL);
}
int main(int argc, char **argv) {
    g_ppm = atof(argv[1]); g_latency = atof(argv[2]); g_file = fopen(argv[3], "w");
    strcpy(s_id, "0200000000AA");
    if (sync_start() || port_task(output_task, NULL) != pdPASS) return 1;
    atomic_store(&s_on, true);
    puts("ready"); fflush(stdout); getchar();
    sync_stats_t st; sync_get_stats(&st);
    printf("%%d %%u %%u %%u %%u %%d\\n", (int)st.error_us, st.received, st.recovered, st.lost, st.resyncs, atomic_load(&s_shift_us));
    fclose(g_file);
    return 0;
}
"""


def now_us():
    return time.clock_gettime_ns(time.CLOCK_MONOTONIC) // 1000


class Coder:
    """The leader's side of firmware/main/stretch.c"""
    READ = ctypes.CFUNCTYPE(None, ctypes.c_int64, ctypes.POINTER(ctypes.c_float), ctypes.c_int)

    def __init__(self, tmp, rate):
        lib = ctypes.CDLL(f"{tmp}/stretch.so")
        self.e, self.out, self.sound = ctypes.create_string_buffer(65536), ctypes.create_string_buffer(1200), {}
        lib.stretch_encode.argtypes = [ctypes.c_void_p, ctypes.c_int64, self.READ, ctypes.c_void_p]
        self.enc = ctypes.create_string_buffer(65536)
        lib.stretch_enc_init(self.e, self.enc, rate)
        self.encode, self.read = lib.stretch_encode, self.READ(self._read)

    def _read(self, first, out, n):
        for i in range(n):
            out[2 * i] = out[2 * i + 1] = self.sound.get(first + i, 0) / 32768

    def __call__(self, index):
        size = self.encode(self.e, index, self.read, self.out)
        return self.out.raw[:size]


def lead(sock, port, rate, seconds, drop, coder):
    """Sends a click every half second; returns when each is due. coder: coded from the third second to the fifth"""
    session, frames, sent = random.getrandbits(32) | 1, 360, {}
    n_of = (1440 if rate > 48000 else 720) // frames       # packets that a coded one takes the place of
    head = lambda kind: struct.pack("<2sBBI", b"AS", 1, kind, session)
    to, start, stop = ("127.0.0.1", port), now_us() + 600000, threading.Event()

    def answer():
        sock.settimeout(0.2)
        while not stop.is_set():
            try:
                data = sock.recv(2048)
            except socket.timeout:
                continue
            t2, kind = now_us(), data[3]
            if kind == 4:
                sock.sendto(head(5) + data[8:16] + struct.pack("<qq", t2, now_us()), to)
            elif kind == 6:
                seq, mask = struct.unpack("<IQ", data[8:20])
                for i in range(64):
                    if mask >> i & 1 and seq + i in sent:
                        sock.sendto(sent[seq + i], to)

    t = threading.Thread(target=answer)
    t.start()
    clicks = []
    if coder:
        coder.sound = {k * rate // 2: 28000 for k in range(1, int(2 * seconds) + 1)}
    for seq in range(int(seconds * rate / frames)):
        first = seq * frames
        at = start + first * 1000000 // rate
        pcm = array.array("h", bytes(frames * 4))
        n = -first % (rate // 2)
        if n < frames and first + n:
            pcm[2 * n] = pcm[2 * n + 1] = 28000
            clicks.append(start + (first + n) * 1e6 / rate)
        body = struct.pack("<IIHBBq", seq, rate, frames, 1, 0, at) + pcm.tobytes()
        sent[seq] = head(2) + body[:11] + b"\1" + body[12:]
        while now_us() < at - 200000:
            time.sleep(0.001)
        if coder and 2 * rate < first - first % (n_of * frames) < 5 * rate:
            if seq % n_of:
                continue
            data = struct.pack("<Iq", seq, at), coder(seq // n_of)
            for i in range(n_of):
                sent[seq + i] = head(15) + data[0] + b"\1" + data[1]
            body = data[0] + b"\0" + data[1]
            if random.random() >= drop:
                sock.sendto(head(15) + body, to)
            continue
        if random.random() >= drop:
            sock.sendto(head(2) + body, to)
    sock.sendto(head(3) + struct.pack("<I", len(sent)), to)
    time.sleep(0.6)
    stop.set()
    t.join()
    return clicks


def play(tmp, n, rate, ppm, latency, drop, late, coded=False):
    """Returns whether it went well and a line about it."""
    exe, port = f"{tmp}/phone{n}", PORT + n
    subprocess.run(["cc", "-O2", "-Wall", "-D_GNU_SOURCE", f"-DCONFIG_ARIA_SYNC_PORT={port}", "-I", tmp, "-I", CPP, "-I", MAIN,
                    f"{tmp}/phone.c", f"{MAIN}/sync.c", f"{MAIN}/sync_core.c", f"{MAIN}/stretch.c", f"{MAIN}/link_codec.c", "-o", exe, "-lpthread", "-lm"], check=True)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 0))
    p = subprocess.Popen([exe, str(ppm), str(latency), f"{exe}.heard"], stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=open(f"{exe}.log", "w"), text=True)
    p.stdout.readline()
    clicks = lead(sock, port, rate, 7, drop, Coder(tmp, rate) if coded else None)
    stats, _ = p.communicate("\n")
    error, received, recovered, lost, resyncs, behind = map(int, stats.split())
    sock.close()
    heard = []                                 # [time of the peak, its height, last sample]
    for line in open(f"{exe}.heard"):
        at, l, r = map(float, line.split())
        if heard and at - heard[-1][2] < 2000:
            heard[-1][2] = at
            if abs(l) > heard[-1][1]:
                heard[-1][:2] = at, abs(l)
        else:
            heard.append([at, abs(l), at])
    off = [h[0] - behind - min(clicks, key=lambda c: abs(c + behind - h[0])) for h in heard]
    settled = off[4:]
    good = (len(clicks) - 2 <= len(heard) <= len(clicks) and lost == 0 and resyncs <= 1 and settled
            and max(map(abs, settled)) < 300 and abs(behind / 1000 - late) < 15)
    text = (f"{'ok  ' if good else 'FAIL'} {rate} Hz, clock {ppm:+d} ppm, {latency} ms to the ear{', partly coded' if coded else ''}: "
            f"{len(heard)} of {len(clicks)} clicks, off by {min(settled or [0]):+.0f} to {max(settled or [0]):+.0f} us "
            f"(first ones {', '.join(f'{o:+.0f}' for o in off[:4])}), {behind / 1000:.0f} ms later on purpose, "
            f"{recovered} recovered, {lost} lost, {resyncs} resyncs")
    return bool(good), text if good else text + "\n" + open(f"{exe}.log").read()


def main():
    random.seed(1)
    with tempfile.TemporaryDirectory() as tmp:
        for h in ("esp_err esp_heap_caps esp_log esp_timer freertos/FreeRTOS freertos/idf_additions freertos/semphr "
                  "freertos/task lwip/sockets sdkconfig").split():
            os.makedirs(os.path.dirname(f"{tmp}/{h}"), exist_ok=True)
            open(f"{tmp}/{h}.h", "w").write('#pragma once\n#include "port.h"\n')
        os.makedirs(f"{tmp}/aaudio")
        os.makedirs(f"{tmp}/android")
        open(f"{tmp}/aaudio/AAudio.h", "w").write(AAUDIO)
        open(f"{tmp}/android/log.h", "w").write(
            "#pragma once\n#include <stdio.h>\n#include <unistd.h>\n#define ANDROID_LOG_WARN 0\n#define ANDROID_LOG_INFO 0\n"
            '#define __android_log_print(l, t, ...) (fprintf(stderr, __VA_ARGS__), fputc(10, stderr))\n')
        open(f"{tmp}/phone.c", "w").write(PHONE % CPP)
        #        rate, phone's clock, its latency, lost packets, how much later it is on purpose
        cases = ((44100, 60, 25, 0.02, 0), (48000, -45, 60, 0, 0), (96000, 0, 25, 0, 0), (44100, 20, 240, 0, 80),
                 (44100, 30, 25, 0.02, 0, True), (96000, -20, 25, 0.02, 0, True))
        subprocess.run(["cc", "-O2", "-shared", "-fPIC", f"{MAIN}/stretch.c", f"{MAIN}/link_codec.c", "-o", f"{tmp}/stretch.so", "-lm"], check=True)
        with ThreadPoolExecutor(len(cases)) as pool:
            results = list(pool.map(lambda c: play(tmp, c[0], *c[1]), enumerate(cases)))
    print("\n".join(text for _, text in results))
    sys.exit(0 if all(good for good, _ in results) else 1)


if __name__ == "__main__":
    main()
