#!/bin/sh
# Regenerates schematic and board, routes, and runs ERC and DRC.
# Close the project in KiCad first.
set -e
cd "$(dirname "$0")/.."
KICAD=${KICAD:-/h/KiCad/10.0/bin}
python gen/gen_sch.py
"$KICAD/python.exe" gen/gen_pcb.py | tail -1
"$KICAD/python.exe" gen/route.py 2>&1 | grep -E "Freerouting:|segments|UNROUTED|rror" || true
rm -rf gen/__pycache__
"$KICAD/kicad-cli.exe" sch erc --severity-all --exit-code-violations -o "${TMPDIR:-/tmp}/board-02a-erc.rpt" board-02a.kicad_sch
"$KICAD/kicad-cli.exe" pcb drc --schematic-parity --severity-all --exit-code-violations -o "${TMPDIR:-/tmp}/board-02a-drc.rpt" board-02a.kicad_pcb
