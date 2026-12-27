#!/usr/bin/env bash
# Nothing may touch: the finished device, every step of sliding the board in, and the way in from below.
# Prints the size of what overlaps, in mm3.
set -u
cd "$(dirname "$0")"; mkdir -p ../out
bad=0
try() {  # name, part, more settings
  local f=../out/check-$1.stl; rm -f "$f"
  if ! openscad -o "$f" -D "part=\"$2\"" ${3:+-D "$3"} --export-format binstl case.scad > ../out/check.log 2>&1 && ! grep -q "top level object is empty" ../out/check.log; then cat ../out/check.log; bad=1; return; fi
  if grep -qi "warning" ../out/check.log; then grep -i warning ../out/check.log; fi
  if [ -s "$f" ]; then
    python3 - "$1" "$f" <<'P' || bad=1
import struct, sys
data = open(sys.argv[2], "rb").read()
n = struct.unpack("<I", data[80:84])[0]
v, lo, hi = 0, [1e9] * 3, [-1e9] * 3
for i in range(n):
    p = struct.unpack("<9f", data[84 + 50 * i + 12:84 + 50 * i + 48]); a, b, c = p[:3], p[3:6], p[6:]
    v += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6
    for q in (a, b, c):
        lo = [min(x, y) for x, y in zip(lo, q)]; hi = [max(x, y) for x, y in zip(hi, q)]
if abs(v) < 0.01: print(f"{sys.argv[1]}: ok (only touching)"); sys.exit(0)
print(f"{sys.argv[1]}: OVERLAP {abs(v):.2f} mm3 at", " ".join(f"{a:.1f}..{b:.1f}" for a, b in zip(lo, hi))); sys.exit(1)
P
  else echo "$1: ok"; fi
}
if [ "${1:-}" = parts ]; then try top-and-base check_parts; try display check_display; exit $bad; fi
if [ $# -gt 0 ]; then for s in "$@"; do try "step-$s" check_top "$s"; done; exit $bad; fi      # only some steps: ./check.sh "s=4.8;down=3"
for s in 0 1.2 2.4 3.6 4.8; do try "slide-$s" check_top "s=$s"; done
for d in 3 8 14 20 26; do try "from-below-$d" check_top "s=4.8;down=$d"; done
try base check_base; try top-and-base check_parts; try display check_display; try display-slide check_display "s=4.8"
[ $bad = 0 ] && echo "case: no collisions" || { echo "case: COLLISIONS"; exit 1; }
