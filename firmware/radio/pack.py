#!/usr/bin/env python3
"""Packs the ESP32's program for the S3, which writes it to the ESP32 (main/radio_flash.h has the format).

pack.py BUILD_FOLDER OUTPUT
"""
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

START = 0x1000                             # what is in front of it an ESP32 does not use

build = Path(sys.argv[1])
image = bytearray()
for at, name in sorted((int(a, 0), n) for a, n in json.loads((build / "flasher_args.json").read_text())["flash_files"].items()):
    assert at >= START + len(image), name
    image += b"\xff" * (at - START - len(image)) + (build / name).read_bytes()
image += b"\xff" * (-len(image) % 4)
packed = zlib.compress(image, 9)
Path(sys.argv[2]).write_bytes(struct.pack("<II", len(image), len(packed)) + hashlib.md5(image).hexdigest().encode() + packed)
print(f"{len(image)} bytes for the ESP32, packed {len(packed)}")
