#!/usr/bin/env bash
# Draws, routes, checks and exports the board. Results are in out/.
#   FREEROUTING=/path/to/freerouting-cli ./build.sh
# Also needs rsvg-convert (librsvg2-bin). Freerouting (the autorouter): https://github.com/freerouting/freerouting/releases
set -euo pipefail
cd "$(dirname "$0")"
FREEROUTING=${FREEROUTING:-freerouting-cli}
N=aria-carrier
mkdir -p out
python3 generate.py
python3 route.py export
"$FREEROUTING" -de out/$N.dsn -do out/$N.ses -mp 60 > out/freerouting.log 2>&1
python3 route.py import
kicad-cli sch erc --severity-error --exit-code-violations -o out/erc.rpt $N.kicad_sch
kicad-cli pcb drc --severity-error --schematic-parity --exit-code-violations -o out/drc.rpt $N.kicad_pcb
rm -rf out/gerbers && mkdir -p out/gerbers
kicad-cli pcb export gerbers -l F.Cu,B.Cu,F.Mask,B.Mask,F.SilkS,B.SilkS,Edge.Cuts -o out/gerbers/ $N.kicad_pcb > /dev/null
kicad-cli pcb export drill --excellon-separate-th -o out/gerbers/ $N.kicad_pcb > /dev/null
(cd out/gerbers && zip -q ../$N-gerbers.zip *)
kicad-cli sch export pdf -o out/schematic.pdf $N.kicad_sch > /dev/null
# For checking against the real modules: print at 100 %, lay the modules on it.
kicad-cli pcb export svg -l F.SilkS,F.Mask,Edge.Cuts --mode-single --black-and-white --page-size-mode 2 --exclude-drawing-sheet -o out/print.svg $N.kicad_pcb > /dev/null
python3 template.py out/print.svg out/print-1to1.svg && rsvg-convert -f pdf -o out/print-1to1.pdf out/print-1to1.svg && rm out/print.svg out/print-1to1.svg
kicad-cli pcb render --side top --background opaque --zoom 0.92 -w 1500 --height 1450 -o out/top.png $N.kicad_pcb > /dev/null
kicad-cli pcb render --side bottom --background opaque --zoom 0.92 -w 1500 --height 1450 -o out/bottom.png $N.kicad_pcb > /dev/null
kicad-cli pcb export svg -l F.Cu,F.Mask,Edge.Cuts --mode-single --page-size-mode 2 --exclude-drawing-sheet -o out/copper-front.svg $N.kicad_pcb > /dev/null
kicad-cli pcb export svg -l B.Cu,B.Mask,Edge.Cuts --mode-single --page-size-mode 2 --exclude-drawing-sheet -o out/copper-back.svg $N.kicad_pcb > /dev/null
kicad-cli pcb export step --force --board-only -o out/board.step $N.kicad_pcb > /dev/null
mkdir -p preview && cp out/top.png out/bottom.png out/print-1to1.pdf out/schematic.pdf out/board.step preview/
echo "done: out/"
