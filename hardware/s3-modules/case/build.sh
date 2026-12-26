#!/usr/bin/env bash
# Makes the files to print and the pictures, after checking that nothing collides. Needs OpenSCAD 2021.01 or newer.
# (some minutes; on a computer without a screen also xvfb-run)   ./build.sh fast: without the check
set -euo pipefail
cd "$(dirname "$0")"
${PYTHON:-python3} board.py
[ "${1:-}" = fast ] || ./check.sh
for p in top base dust_plug test; do
  openscad -o "$p.3mf" -D "part=\"$p\"" case.scad > ../out/case.log 2>&1 || { cat ../out/case.log; exit 1; }
  grep -q "Simple: *yes" ../out/case.log || { echo "$p is not a clean solid"; exit 1; }
done
X=""; [ -n "${DISPLAY:-}" ] || [ "$(uname)" = Darwin ] || X="xvfb-run -a"
shot() { $X openscad -o "../out/case-$1.png" -D "part=\"$2\"" --camera="$3" --imgsize=1300,1000 --projection=p --colorscheme=Tomorrow case.scad > /dev/null 2>&1; }
shot front all 45,35,12,62,0,-28,330
shot back all 45,35,12,65,0,152,330
shot open open 45,35,22,62,0,-28,400
shot inside inside 45,35,10,35,0,-20,330
${PYTHON:-python3} - <<'P'
from PIL import Image
views = [Image.open(f"../out/case-{n}.png").convert("RGB") for n in ("front", "back", "open", "inside")]
w, h = views[0].size
out = Image.new("RGB", (2 * w, 2 * h), "white")
for i, v in enumerate(views):
    out.paste(v, (w * (i % 2), h * (i // 2)))
out.resize((w * 3 // 2, h * 3 // 2), Image.LANCZOS).save("case.png", optimize=True)
P
echo "done: top.3mf, base.3mf, dust_plug.3mf, test.3mf, case.png"
