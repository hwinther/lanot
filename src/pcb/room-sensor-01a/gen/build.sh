#!/bin/sh
# Regenerates schematic and board, routes, and runs ERC and DRC, using the
# generator scripts of board 02a. Close the project in KiCad first.
set -e
cd "$(dirname "$0")/.."
NAME=room-sensor-01a
KICAD=${KICAD:-/h/KiCad/10.0/bin}
GEN=../board-02a/gen
LANOT_DESIGN_DIR="$(pwd -W 2>/dev/null || pwd)/gen"
export LANOT_DESIGN_DIR
python $GEN/gen_sch.py
"$KICAD/python.exe" $GEN/gen_pcb.py | tail -1
"$KICAD/python.exe" $GEN/route.py 2>&1 | grep -E "Freerouting:|segments|UNROUTED|rror" || true
rm -rf gen/__pycache__ $GEN/__pycache__
"$KICAD/kicad-cli.exe" sch erc --severity-all --exit-code-violations -o "${TMPDIR:-/tmp}/$NAME-erc.rpt" $NAME.kicad_sch
"$KICAD/kicad-cli.exe" pcb drc --schematic-parity --severity-all --exit-code-violations -o "${TMPDIR:-/tmp}/$NAME-drc.rpt" $NAME.kicad_pcb
