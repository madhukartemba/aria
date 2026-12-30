#!/usr/bin/env python3
"""Tests on a PC what connects the S3 with the ESP32 on hardware/s3-modules: runs the real radio_flash.c against a made-up
ESP32 with the loader of its ROM, and hci_h4.h with made-up packets. Run it after any change to these or to radio/pack.py;
some seconds, needs a C compiler. With a build of the firmware for that board it also takes the real program apart.

The made-up loader follows esptool, which talks to the real one. It cannot say anything about the wires.
"""
import ctypes, hashlib, pathlib, random, struct, subprocess, sys, tempfile, zlib

HERE = pathlib.Path(__file__).resolve().parent
MAIN = HERE.parent / "main"
FLASHED, WAS_THERE, NO_LOADER, FAILED = range(4)
WRITE = ctypes.CFUNCTYPE(None, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
READ = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.c_uint32)
STEP = ctypes.CFUNCTYPE(None, ctypes.c_int)
failed = 0


def check(ok, what):
    global failed
    failed += not ok
    print("ok     " if ok else "FAIL   ", what)


def slip(data):
    return b"\xc0" + data.replace(b"\xdb", b"\xdb\xdd").replace(b"\xc0", b"\xdb\xdc") + b"\xc0"


class Rom:
    """An ESP32 that was started with GPIO 0 low."""

    def __init__(self, flash=b"", deaf=0, spoil=(), noise=False, dead_after=None):
        self.flash = bytearray(flash.ljust(4 << 20, b"\xff"))
        self.deaf, self.spoil, self.noise, self.dead_after = deaf, set(spoil), noise, dead_after
        self.rx, self.tx = b"", b"rst:0x1 (POWERON_RESET),boot:0x3 (DOWNLOAD_BOOT)\r\nwaiting for download\r\n" if noise else b""
        self.synced = self.attached = self.sized = False
        self.ms = self.begun = self.blocks = 0
        self.regs, self.odd = {}, []

    def expect(self, ok, what):
        if not ok:
            self.odd.append(what)
        return ok

    def reply(self, op, data=b"", bad=0, val=0):
        out = struct.pack("<BBHI", 1, op, len(data) + 4, val) + data + bytes([bad, 5 if bad else 0, 0, 0])
        self.tx += (b"\x00garbage" if self.noise and random.random() < 0.3 else b"") + slip(out)

    def write(self, p, n):
        self.rx += ctypes.string_at(p, n)
        self.ms += n / 11.52
        while self.rx.count(b"\xc0") >= 2:
            head, packet, self.rx = self.rx.split(b"\xc0", 2)
            self.expect(not head, "bytes between packets")
            self.command(packet.replace(b"\xdb\xdc", b"\xc0").replace(b"\xdb\xdd", b"\xdb"))

    def command(self, p):
        if self.dead_after is not None and self.blocks >= self.dead_after:
            return
        zero, op, size, chk = struct.unpack("<BBHI", p[:8])
        data = p[8:]
        self.expect(zero == 0 and size == len(data), f"command {op:#x}: length")
        if op == 0x08:
            self.expect(data == b"\x07\x07\x12\x20" + b"\x55" * 32, "sync")
            self.deaf -= 1
            if self.deaf < 0:
                self.synced = True
                for _ in range(8):
                    self.reply(op, val=0x20120707)
            return
        if not self.expect(self.synced, "a command before the sync"):
            return
        if op == 0x0d:
            self.attached = self.expect(data == bytes(8), "attach")
        elif op == 0x0b:
            self.sized = self.expect(struct.unpack("<6I", data) == (0, 4 << 20, 65536, 4096, 256, 65535), "flash parameters")
        elif op == 0x13:
            at, n, *_ = struct.unpack("<4I", data)
            self.expect(self.attached and self.sized, "flash read before it was set up")
            return self.reply(op, hashlib.md5(self.flash[at:at + n]).hexdigest().encode())
        elif op == 0x09:
            self.expect(len(data) == 16 and data[8:] == b"\xff\xff\xff\xff" + bytes(4), "write a register")
            self.regs[struct.unpack("<I", data[:4])[0]] = struct.unpack("<I", data[4:8])[0]
        elif op == 0x0a:
            return self.reply(op, val=self.regs.get(struct.unpack("<I", data)[0], 0))
        elif op == 0x10:
            self.size, self.count, self.block, self.at = struct.unpack("<4I", data)
            self.expect(self.attached and self.sized and self.block == 0x400 and self.at % 4096 == 0 and self.size % 0x400 == 0, "begin")
            end = self.at + (self.size + 4095) // 4096 * 4096
            self.flash[self.at:end] = b"\xff" * (end - self.at)
            self.ms += self.size / 100
            self.unpack, self.seq, self.begun = zlib.decompressobj(), 0, self.begun + 1
        elif op == 0x11:
            n, seq, a, b = struct.unpack("<4I", data[:16])
            data = data[16:]
            total = 0xef
            for x in data:
                total ^= x
            self.expect(n == len(data) <= 0x400 and a == b == 0, "block")
            if (self.begun, seq) in self.spoil:            # a bit fell over on the way
                return self.reply(op, bad=1)
            if not self.expect(total == chk, "checksum") or not self.expect(seq == self.seq, "order of the blocks"):
                return self.reply(op, bad=1)
            out = self.unpack.decompress(data)
            self.flash[self.at:self.at + len(out)] = out
            self.at += len(out)
            self.seq += 1
            self.blocks += 1
        else:
            self.odd.append(f"unknown command {op:#x}")
            return self.reply(op, bad=1)
        self.reply(op)

    def read(self, p, n, ms):
        if not self.tx:
            self.ms += ms
            return 0
        n = min(n, len(self.tx))
        ctypes.memmove(p, self.tx, n)
        self.tx = self.tx[n:]
        return n


def image_of(program):
    packed = zlib.compress(program, 9)
    return struct.pack("<II", len(program), len(packed)) + hashlib.md5(program).hexdigest().encode() + packed


def flash(rom, image):
    steps = []
    result = lib.t_flash(WRITE(rom.write), READ(rom.read), image, STEP(steps.append))
    return result, steps


def right(rom, program):
    return rom.flash[0x1000:0x1000 + len(program)] == program and set(rom.flash[:0x1000]) == {255} and not rom.odd


with tempfile.TemporaryDirectory() as tmp:
    so = pathlib.Path(tmp) / "radio.so"
    subprocess.run(["cc", "-std=gnu11", "-O1", "-Wall", "-shared", "-fPIC", f"-I{MAIN}", HERE / "radio_test.c", MAIN / "radio_flash.c", "-o", so], check=True)
    lib = ctypes.CDLL(str(so))
random.seed(1)

print("a new program for the ESP32")
real = HERE.parent / "build-modules/esp-idf/main/radio.img"
program = random.randbytes(30000) + b"\xc0\xdb" * 5000 + bytes(60000) + random.randbytes(1234)
if real.exists():
    image = real.read_bytes()
    size, packed = struct.unpack("<II", image[:8])
    program = zlib.decompress(image[40:])
    table, app = program[0x7000:0x7000 + 32], program[0xf000:]
    check(len(program) == size and len(image) == 40 + packed and image[8:40].decode() == hashlib.md5(program).hexdigest(), f"the real one: {size} bytes, packed {packed}")
    check(program[0] == 0xe9 and program[12] == 0 and table[:2] == b"\xaa\x50" and app[0] == 0xe9 and b"aria-radio " in app, "loader, partitions and program of an ESP32 are where it looks for them")
image = image_of(program)
rom = Rom()
result, steps = flash(rom, image)
check(result == FLASHED and right(rom, program) and steps[-1] == 100 and steps == sorted(steps), f"arrives as it is, in about {rom.ms / 1000:.0f} s; {rom.odd}")
rom.tx, before = b"", rom.begun
check(flash(rom, image)[0] == WAS_THERE and rom.begun == before, "the same again: nothing is written")
rom = Rom(deaf=6, noise=True)
check(flash(rom, image)[0] == FLASHED and right(rom, program), f"an ESP32 that wakes up late and says other things between; {rom.odd}")
rom = Rom(flash=random.randbytes(1 << 20))
rom.flash[:0x1000] = b"\xff" * 0x1000
check(flash(rom, image)[0] == FLASHED and right(rom, program), "in the place of another program")
rom = Rom(spoil=[(1, 7), (2, 0)])
check(flash(rom, image)[0] == FLASHED and right(rom, program) and rom.begun == 3, "two blocks get damaged on the way: starts over each time")
rom = Rom(spoil=[(i, 3) for i in range(1, 9)])
check(flash(rom, image)[0] == FAILED and rom.begun == 3, "damaged every time: gives up after three tries")
rom = Rom(deaf=99)
check(flash(rom, image)[0] == NO_LOADER and rom.ms < 5000, f"GPIO 0 is not wired: gives up after {rom.ms / 1000:.1f} s")
rom = Rom(dead_after=5)
check(flash(rom, image)[0] == FAILED and rom.ms < 120000, f"stops answering on the way: gives up after {rom.ms / 1000:.0f} s")
rom = Rom(noise=True)
ok = lib.t_regs(WRITE(rom.write), READ(rom.read))
check(ok == 1 and rom.regs == {0x3ff44008: 0xc0db00ff} and not rom.odd, f"the board test's commands: a register written and read; {rom.odd}")


class Babble(Rom):
    def write(self, p, n):
        self.ms += n / 11.52

    def read(self, p, n, ms):
        self.total = getattr(self, "total", 0) + n
        ctypes.memmove(p, random.randbytes(n), n)
        return n


rom = Babble()
sys_limit = 5_000_000
check(flash(rom, image)[0] == NO_LOADER and rom.total < sys_limit, f"nothing but noise: gives up after {rom.total} bytes")

print("packets of the Bluetooth radio")
for _ in range(300):
    packets = []
    for _ in range(random.randrange(1, 12)):
        if random.random() < 0.5:
            n = random.choice([0, 1, 27, 679, 1021, random.randrange(1022)])
            packets.append(b"\x02" + random.randbytes(2) + struct.pack("<H", n) + random.randbytes(n))
        else:
            n = random.choice([0, 1, 255, random.randrange(256)])
            packets.append(b"\x04" + random.randbytes(1) + bytes([n]) + random.randbytes(n))
    stream = b"".join(packets)
    pieces = bytes(random.randrange(1, 256) for _ in range(9)) if random.random() < 0.8 else b"\x01"
    out = ctypes.create_string_buffer(len(stream) + 2 * len(packets) + 1)
    n = lib.t_h4(stream, len(stream), pieces, len(pieces), out)
    if n < 0 or out.raw[:n] != b"".join(struct.pack("<H", len(p)) + p for p in packets):
        check(False, "a stream came out differently")
        break
else:
    check(True, "300 streams, cut anywhere: every packet comes out whole")
out = ctypes.create_string_buffer(5000)
for bad, what in ((b"\x04\x0e\x01\x00" + b"\x00", "a byte too many"), (b"\x02\x00\x00\xff\xff", "a length that cannot be"), (b"\xff\xff", "noise")):
    check(lib.t_h4(bad, len(bad), b"\x03", 1, out) == -1, f"{what}: noticed")

print("connections, for when the radio is lost")
up = lambda handle, bad=0: bytes([4, 3, 11, bad]) + struct.pack("<H", handle) + bytes(8)
down = lambda handle, bad=0: bytes([4, 5, 4, bad]) + struct.pack("<H", handle) + b"\x13"
for what, packets, left in (
        ("none", [b"\x04\x0e\x04\x01\x03\x0c\x00"], []),
        ("one", [up(0x80)], [0x80]),
        ("one that failed, one that ended", [up(0x80, 4), up(0x81), down(0x81)], []),
        ("two, the first ended", [up(0x80), up(0x81), down(0x80)], [0x81]),
        ("an end that failed", [up(0x80), down(0x80, 2)], [0x80]),
        ("sound does not count", [b"\x02\x03\x0b\x00" + bytes(20)], []),
        ("more than there is room for", [up(h) for h in range(9)], [0, 1, 2, 3])):
    n = lib.t_links(b"".join(bytes([len(p)]) + p for p in packets), sum(len(p) + 1 for p in packets), out)
    ends = [out.raw[i:i + 7] for i in range(0, n, 7)]
    check(sorted(ends) == sorted(b"\x04\x05\x04\x00" + struct.pack("<H", h) + b"\x08" for h in left), f"{what}: {len(left)} to end")

print("frequencies beside the Wi-Fi")
for wifi, second in [(w, 0) for w in range(1, 14)] + [(1, 1), (6, -1), (6, 1), (11, -1)]:
    m = (ctypes.c_uint8 * 10)()
    used = lib.t_afh(wifi, second, m)
    free = [2402 + k for k in range(79) if m[k // 8] >> (k & 7) & 1]
    middles = [2407 + 5 * wifi] + ([2407 + 5 * wifi + 20 * second] if second else [])
    if not used or len(free) < 20 or any(abs(f - c) < 10 for f in free for c in middles) or m[9] & 0x80 or any(abs(f - c) > 32 and f not in free for f in range(2402, 2481) for c in middles[:1]):
        check(False, f"channel {wifi}, {second}: {free}")
        break
else:
    check(True, "leaves out what the Wi-Fi uses, and keeps more than the 20 channels that Bluetooth needs")
m = (ctypes.c_uint8 * 10)()
check(not lib.t_afh(0, 0, m) and bytes(m) == b"\xff" * 9 + b"\x7f", "no Wi-Fi: all of them")

print(f"{failed} FAILED" if failed else "all passed")
sys.exit(failed != 0)
