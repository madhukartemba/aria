# Releases of the firmware

Speakers look for new firmware by themselves and install it when nobody listens. Every version is a GitHub release
`fw-vX.Y.Z` with one image for each board, and `firmware/release.txt` on `main` says which is the newest.

| Address | Leads to |
|---|---|
| <https://aria.madhukartemba.in/firmware.txt> | `firmware/release.txt` on `main` |
| `https://aria.madhukartemba.in/firmware/fw-vX.Y.Z/aria-s3-pro.bin` | the image in that release for an S3-PRO on loose wires |
| `https://aria.madhukartemba.in/firmware/fw-vX.Y.Z/aria-s3-modules.bin` | the one for `hardware/s3-modules/`, with Bluetooth |

Both are redirects in `website/public/_redirects` on Cloudflare. Every speaker has them built in, so keep them; if the
files move, only the redirects change.

## Publishing one

```bash
printf -- '- Line-in starts faster\n' > /tmp/notes.md
tools/release_firmware.sh 1.0.1 /tmp/notes.md --dry-run     # everything but publishing
tools/release_firmware.sh 1.0.1 /tmp/notes.md
```

It needs a clean, pushed `main`, ESP-IDF, Python's `cryptography`, `gh` (logged in) and the signing key. Try the image of the dry run on a
speaker first (`curl --data-binary @firmware/build-release/out/aria-s3-pro.bin http://<address>/ota`).

**Never publish an image of `firmware/build/`:** it contains the Wi-Fi name and password from `sdkconfig.secrets`. The script builds without
them (`ARIA_RELEASE=1`), and `tools/sign_firmware.py` refuses an image in which it finds them.

To withdraw a release, commit the `release.txt` before it. Speakers that have it already keep it: they never go to an older version by
themselves, so publish a newer one.

## Another board

`CONFIG_ARIA_BOARD` is the name of its image. Add a `build` line to `tools/release_firmware.sh`: a speaker whose board has no image in a release stays as it is.

## The signing key

`~/.config/aria/firmware-key.pem` (ECDSA P-256). Speakers install only what is signed with it; the public half is in `firmware/main/update_key.h`.
Whoever loses it cannot update any speaker over the internet again: each needs one update from a file with a new key in it.
**Keep a copy somewhere safe, and never commit it.** Whoever else has it still needs access to the repository or the website to
reach the speakers.

## What a speaker does (`update.c`, rules in `update_core.c`)

- It looks a few minutes after it starts and then every six hours, not while something plays.
- **When:** it counts at which hours of the day something plays (NVS `update`/`habits`) and installs after half an hour without sound in one
  of the quietest. In its first three days, two hours without sound will do; a release that has waited for a week takes any quiet half hour.
- **One after the other:** it asks the others (`GET /api/update`) and waits while one plays, updates or tries out new firmware, or while one with a lower
  ID is still due. If a version fails on one, the others do not install it by themselves.
- **Quietly:** after such an update there is no startup sound and the display stays dark.
- **Way back:** the new firmware has to be on the network with its web server for a minute. If it starts more than three times without getting that
  far, or has no network for ten minutes, the speaker goes back to the one before. After two failures it does not install that version by itself again.
  This also goes for images sent to `/ota`. What crashes before NVS is up is not caught; try the image first.
- "Update now" in the app or on the website skips all the waiting, not the way back. The display then shows the progress, as it does for an image
  sent to `/ota`; for an update that comes by itself it stays dark.

## Your own firmware

A build of your own is called after the last release and the commits since (`1.0.1-4-gabcdef`) and is replaced by the next release. If your
board has other pins, give it another name in `idf.py menuconfig` → Aria → "Which images of a release are for this board": without an image for it, nothing
is installed.
