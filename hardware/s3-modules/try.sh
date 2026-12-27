#!/usr/bin/env bash
# Tries several orders of the nets and says what came out: ./try.sh 1 2 3 ...   (results in out/try-N/). Then: cp out/try-N/out/aria-modules.ses routing.ses; ./build.sh keep
set -u
cd "$(dirname "$0")"
FREEROUTING=${FREEROUTING:-freerouting-cli}; PYTHON=${PYTHON:-python3}; N=aria-modules
one() {
  d=out/try-$1; rm -rf "$d"; mkdir -p "$d/out"; cp -r ./*.py $N.kicad_* aria.kicad_sym aria.pretty fp-lib-table sym-lib-table "$d"; cd "$d" || exit
  "$PYTHON" route.py export "$1" > /dev/null
  "$FREEROUTING" -de out/$N.dsn -do out/$N.ses -mp 60 -mt 1 --router.job_timeout=00:05:00 --router.autorouter.via_in_pad=false --router.autorouter.via_touching_pad=false --usage_and_diagnostic_data.disable_analytics=true > out/freerouting.log 2>&1
  "$PYTHON" route.py import > /dev/null
  kicad-cli pcb drc --severity-error --schematic-parity -o out/drc.rpt $N.kicad_pcb > /dev/null
  "$PYTHON" check.py > out/check.txt
  echo "order $1: $(grep -c '^\[' out/drc.rpt) DRC errors, $(grep -c BAD out/check.txt) bad, $(grep 'vias,' out/check.txt), audio $(grep -oE 'mm: |: [0-9]+ mm' out/check.txt | grep -oE '[0-9]+' | paste -sd+ | bc) mm, beside $(grep beside out/check.txt | grep -v BAD | grep -oE '[0-9.]+ mm' | grep -oE '[0-9.]+' | paste -sd+ | bc) mm"
}
export -f one; export N FREEROUTING PYTHON
printf '%s\n' "$@" | xargs -P "${JOBS:-3}" -I{} bash -c 'one {}'
