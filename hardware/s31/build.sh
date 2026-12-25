#!/usr/bin/env bash
# Draws, routes, checks and exports the board. Results are in out/.
#   FREEROUTING=/path/to/freerouting-cli ./build.sh
# What to install: docs/setup.md. Needs rsvg-convert, and KiCad's 3D models for the pictures to show the parts. Freerouting (the autorouter): https://github.com/freerouting/freerouting/releases
set -euo pipefail
cd "$(dirname "$0")"
FREEROUTING=${FREEROUTING:-freerouting-cli}
PYTHON=${PYTHON:-python3}              # must be able to "import pcbnew"; on a Mac the one inside KiCad
N=aria-s31
ORDER=${ORDER:-}                       # another order of the nets gives another routing: ORDER=7 ./build.sh
mkdir -p out
"$PYTHON" generate.py
if [ "${1:-}" = place ]; then      # "./build.sh place": placement only, no routing. A picture and the checks that need no tracks
  "$PYTHON" wiring.py
  kicad-cli sch erc --severity-error --exit-code-violations -o out/erc.rpt $N.kicad_sch
  kicad-cli pcb drc --severity-error --schematic-parity -o out/drc.rpt $N.kicad_pcb > /dev/null
  if grep '^\[' out/drc.rpt | grep -v unconnected_items; then echo "see out/drc.rpt"; exit 1; fi
  kicad-cli pcb render --side top --background opaque --rotate 0,0,180 --zoom 0.85 -w 1400 --height 1450 -o out/top.png $N.kicad_pcb > /dev/null
  "$PYTHON" check.py                # the USB pair and the heat vias are drawn already
  "$PYTHON" placement.py
  echo "done: preview/placement.png"; exit
fi
if [ "${1:-}" != keep ]; then      # "./build.sh keep" uses the kept routing, routing.ses (only if no part moved)
  "$PYTHON" route.py export $ORDER
  # Without the first two options 2.6.0 puts vias into the soldering pads, although the board says no; the last one: tell nobody what we do
  "$FREEROUTING" -de out/$N.dsn -do out/$N.ses -mp 60 -mt 1 --router.job_timeout=00:05:00 --router.autorouter.via_in_pad=false --router.autorouter.via_touching_pad=false --usage_and_diagnostic_data.disable_analytics=true > out/freerouting.log 2>&1
else
  cp routing.ses out/$N.ses
fi
"$PYTHON" route.py import
kicad-cli sch erc --severity-error --exit-code-violations -o out/erc.rpt $N.kicad_sch
kicad-cli pcb drc --severity-error --schematic-parity --exit-code-violations -o out/drc.rpt $N.kicad_pcb
"$PYTHON" wiring.py
"$PYTHON" check.py
rm -rf out/gerbers && mkdir -p out/gerbers
kicad-cli pcb export gerbers -l F.Cu,In1.Cu,In2.Cu,B.Cu,F.Mask,B.Mask,F.Paste,F.SilkS,B.SilkS,Edge.Cuts -o out/gerbers/ $N.kicad_pcb > /dev/null
kicad-cli pcb export drill --excellon-separate-th -o out/gerbers/ $N.kicad_pcb > /dev/null
rm -f out/*-gerbers.zip                 # zip would add to an old one
(cd out/gerbers && zip -q ../$N-gerbers.zip *)
"$PYTHON" bom.py && "$PYTHON" jlcpcb.py
kicad-cli sch export pdf -o out/schematic.pdf $N.kicad_sch > /dev/null
"$PYTHON" assembly.py
if command -v rsvg-convert > /dev/null; then rsvg-convert -f pdf -o out/assembly.pdf out/assembly-1.svg out/assembly-2.svg; else echo "no rsvg-convert: assembly.pdf not made"; fi
kicad-cli pcb render --side top --background opaque --rotate 0,0,180 --zoom 0.85 -w 1400 --height 1450 -o out/top.png $N.kicad_pcb > /dev/null
"$PYTHON" placement.py                  # preview/placement.png, with labels
for side in top bottom; do
  kicad-cli pcb render --side $side --background opaque --zoom 0.85 -w 1400 --height 1550 -o out/$side.png $N.kicad_pcb > /dev/null
done
kicad-cli pcb export step --force --subst-models -o out/board.step $N.kicad_pcb > /dev/null
mkdir -p preview && cp out/top.png out/bottom.png out/schematic.pdf out/board.step out/bom.csv preview/
if [ out/assembly.pdf -nt out/assembly-1.svg ]; then cp out/assembly.pdf preview/; fi
mkdir -p preview/jlcpcb && cp out/jlcpcb/*.csv out/$N-gerbers.zip preview/jlcpcb/
echo "done: out/"
