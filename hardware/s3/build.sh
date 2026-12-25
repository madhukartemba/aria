#!/usr/bin/env bash
# Draws, routes, checks and exports the board. Results are in out/.
#   FREEROUTING=/path/to/freerouting-cli ./build.sh
# What to install: docs/setup.md. Needs rsvg-convert, and KiCad's 3D models for the pictures to show the parts. Freerouting (the autorouter): https://github.com/freerouting/freerouting/releases
set -euo pipefail
cd "$(dirname "$0")"
FREEROUTING=${FREEROUTING:-freerouting-cli}
PYTHON=${PYTHON:-python3}              # must be able to "import pcbnew"; on a Mac the one inside KiCad
N=aria-s3
mkdir -p out
"$PYTHON" generate.py
if [ "${1:-}" != keep ]; then      # "./build.sh keep" uses the last routing again (only if no part moved)
  "$PYTHON" route.py export
  "$FREEROUTING" -de out/$N.dsn -do out/$N.ses -mp 60 > out/freerouting.log 2>&1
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
"$PYTHON" assembly.py && rsvg-convert -f pdf -o out/assembly.pdf out/assembly-1.svg out/assembly-2.svg
for side in top bottom; do
  kicad-cli pcb render --side $side --background opaque --zoom 0.95 -w 1400 --height 1550 -o out/$side.png $N.kicad_pcb > /dev/null
done
kicad-cli pcb export step --force --subst-models -o out/board.step $N.kicad_pcb > /dev/null
mkdir -p preview && cp out/top.png out/bottom.png out/assembly.pdf out/schematic.pdf out/board.step out/bom.csv preview/
mkdir -p preview/jlcpcb && cp out/jlcpcb/*.csv out/$N-gerbers.zip preview/jlcpcb/
echo "done: out/"
