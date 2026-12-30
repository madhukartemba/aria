#!/usr/bin/env python3
"""Writes and signs release.txt, which tells speakers about new firmware (docs/firmware-release.md, update_core.h).

    tools/sign_firmware.py 1.2.3 notes.md release.txt s3-pro=aria-s3-pro.bin

Refuses images that everybody must not see: with Wi-Fi credentials from sdkconfig.secrets, or with paths of this computer.
"""
import hashlib, os, re, sys
from pathlib import Path
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

ROOT = Path(__file__).resolve().parent.parent
KEY = Path(os.environ.get("ARIA_FIRMWARE_KEY", "~/.config/aria/firmware-key.pem")).expanduser()


def die(why):
    sys.exit(f"release: {why}")


def secrets():
    found = [str(Path.home()).encode()]
    for file in (ROOT / "firmware/sdkconfig.secrets", Path("~/.wifi.env").expanduser()):
        if file.exists():
            for line in file.read_text().splitlines():
                value = line.partition("=")[2].strip().strip("\"'")
                if not line.startswith("#") and len(value) >= 4:
                    found.append(value.encode())
    return found


def main():
    version, notes, out, *images = sys.argv[1:]
    text = f"aria-firmware 1\nversion {version}\n"
    for image in images:
        board, _, path = image.partition("=")
        data = Path(path).read_bytes()
        if any(s in data for s in secrets()):
            die(f"{path} contains Wi-Fi credentials or paths of this computer: never publish it")
        if data[48:80].rstrip(b"\0").decode() != version:   # esp_app_desc_t.version
            die(f"{path} says it is version {data[48:80].rstrip(bytes(1)).decode()}")
        text += f"image {board} {len(data)} {hashlib.sha256(data).hexdigest()}\n"
    changes = [line.strip() for line in Path(notes).read_text().splitlines() if line.startswith("- ")]
    if not changes or max(len(c.encode()) for c in changes) > 250 or sum(len(c.encode()) for c in changes) > 1100:
        die("notes: at least one line with \"- \", none above 250 bytes, all together no more than 1100")
    text += "".join(c + "\n" for c in changes)

    key = serialization.load_pem_private_key(KEY.read_bytes(), None)
    known = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2}),", (ROOT / "firmware/main/update_key.h").read_text()))
    if key.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint) != known:
        die(f"{KEY} does not belong to firmware/main/update_key.h")
    r, s = decode_dss_signature(key.sign(text.encode(), ec.ECDSA(hashes.SHA256())))
    text += f"sig {r:064x}{s:064x}\n"
    if len(text.encode()) >= 2048:
        die("too long for a speaker")
    Path(out).write_text(text)


main()
