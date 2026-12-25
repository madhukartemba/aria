#!/usr/bin/env bash
# Runs all simulations side by side (about half a minute). Results: ../out/sim/*.txt    ./run.sh [board.kicad_pcb]
set -euo pipefail
cd "$(dirname "$0")"
PYTHON=${PYTHON:-python3}              # must be able to "import pcbnew"; on a Mac the one inside KiCad
BOARD=${1:-../aria-s31.kicad_pcb}
OUT=../out/sim; mkdir -p $OUT
cc -O2 -o $OUT/i2s_leak i2s_leak.c -lm
cc -O2 -o $OUT/tracks tracks.c -lm
cc -O3 -ffast-math -o $OUT/touch touch.c -lm
pids=(); failed=
for s in audio supply_noise gerber usb power tolerance esd; do "$PYTHON" $s.py > $OUT/$s.txt 2> $OUT/$s.log & pids+=($!); done
for s in crosstalk supply_lines ground heat emc touch; do "$PYTHON" $s.py "$BOARD" > $OUT/$s.txt 2> $OUT/$s.log & pids+=($!); done
for p in "${pids[@]}"; do wait "$p" || failed=1; done
$OUT/i2s_leak "$(sed -n 's/^for i2s_leak: \(.*\) fF/\1/p' $OUT/crosstalk.txt)" 5000 100 > $OUT/i2s_leak.txt
for s in audio crosstalk i2s_leak supply_lines supply_noise ground gerber usb power tolerance heat emc esd touch; do echo "== $s"; cat $OUT/$s.txt; done
[ -z "$failed" ] || { echo "FAILED: look for BAD above, or in $OUT/*.log"; exit 1; }
