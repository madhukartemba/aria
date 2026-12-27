#!/usr/bin/env bash
# Draws, routes, checks and exports the board. Results are in out/.
#   ./build.sh place                                    placement only: no routing, picture and checks
#   FREEROUTING=/path/to/freerouting-cli ./build.sh     everything
# What to install: docs/setup.md (KiCad 9, Freerouting, librsvg; python3 with Pillow for the picture).
set -euo pipefail
cd "$(dirname "$0")"
FREEROUTING=${FREEROUTING:-freerouting-cli}
PYTHON=${PYTHON:-python3}              # must be able to "import pcbnew"; on a Mac the one inside KiCad
N=aria-modules
mkdir -p out preview
"$PYTHON" generate.py
kicad-cli sch erc --severity-error --exit-code-violations -o out/erc.rpt $N.kicad_sch
kicad-cli sch export pdf -o out/schematic.pdf $N.kicad_sch > /dev/null
# For checking against the real modules: print at 100 %, lay the modules on it.
kicad-cli pcb export svg -l F.SilkS,F.Mask,Edge.Cuts --mode-single --black-and-white --page-size-mode 2 --exclude-drawing-sheet -o out/print.svg $N.kicad_pcb > /dev/null
"$PYTHON" template.py out/print.svg out/print-1to1.svg && rsvg-convert -f pdf -o out/print-1to1.pdf out/print-1to1.svg && rm out/print.svg out/print-1to1.svg
cp out/schematic.pdf out/print-1to1.pdf preview/
if [ "${1:-}" = place ]; then
  kicad-cli pcb drc --severity-error --schematic-parity -o out/drc.rpt $N.kicad_pcb > /dev/null
  if grep '^\[' out/drc.rpt | grep -v unconnected_items; then echo "see out/drc.rpt"; exit 1; fi
  "$PYTHON" placement.py
  echo "done: preview/placement.png (nothing is routed)"; exit
fi
if [ "${1:-}" != keep ]; then          # "./build.sh keep" uses the kept routing, routing.ses (only if no part moved)
  "$PYTHON" route.py export ${ORDER:-}  # another order of the nets gives another routing: ORDER=7 ./build.sh
  # Without the first two options 2.6.0 puts vias into the soldering pads; the last one: tell nobody what we do
  "$FREEROUTING" -de out/$N.dsn -do out/$N.ses -mp 60 -mt 1 --router.job_timeout=00:05:00 --router.autorouter.via_in_pad=false --router.autorouter.via_touching_pad=false --usage_and_diagnostic_data.disable_analytics=true > out/freerouting.log 2>&1
else
  cp routing.ses out/$N.ses
fi
"$PYTHON" route.py import
kicad-cli pcb drc --severity-error --schematic-parity --exit-code-violations -o out/drc.rpt $N.kicad_pcb
"$PYTHON" check.py
rm -rf out/gerbers && mkdir -p out/gerbers
kicad-cli pcb export gerbers --subtract-soldermask -l F.Cu,B.Cu,F.Mask,B.Mask,F.SilkS,B.SilkS,Edge.Cuts -o out/gerbers/ $N.kicad_pcb > /dev/null
kicad-cli pcb export drill --excellon-separate-th -o out/gerbers/ $N.kicad_pcb > /dev/null
rm -f out/$N-gerbers.zip
(cd out/gerbers && zip -q ../$N-gerbers.zip *)
"$PYTHON" placement.py
kicad-cli pcb render --side bottom --background opaque --zoom 0.92 -w 1500 --height 1400 -o out/bottom.png $N.kicad_pcb > /dev/null
cp out/top-bare.png preview/top.png                      # from placement.py, without the modules
cp out/bottom.png out/$N-gerbers.zip preview/
echo "done: out/"
