#!/bin/sh
# bench.sh ZIP [LISTS] -- bench.c on the M33 model (tools/armcount): what
# the proof board costs on the cart a list. ZIP is MAME's astdelux.zip; its
# ROMs go into a file in $TMPDIR for armcount's --load, never kept. ARM_PY
# is the armcount venv's python3 (docs/testing.md).
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../../.." && pwd)
zip=${1:?usage: bench.sh astdelux.zip [lists]}
lists=${2:-600}
work=$(mktemp -d "${TMPDIR:-/tmp}/astdelux-bench.XXXXXX")
trap 'rm -rf "$work"' EXIT
for f in 036800-02.r2 036799-01.np2 036430-02.d1 036431-02.ef1 036432-02.fh1 036433-03.j1 034602-01.c8; do
    unzip -p "$zip" "$f"
done > "$work/roms.bin"
"$kit/tools/armcount/build.sh" "$work/bench.elf" "$here/bench.c" "$kit/lib/avgdvg/vgdraw.c" \
    --hot "$kit/lib/pokey/pokey.c" "$kit/lib/avgdvg/avgdvg.c" -- -I"$here" -DAVGDVG_MAXVECT=1024
arm-none-eabi-size "$work/bench.elf"
"${ARM_PY:-python3}" "$kit/tools/armcount/armcount.py" "$work/bench.elf" --lists "$lists" --from 30 \
    --load "bench_data=$work/roms.bin" --mhz 150,200
