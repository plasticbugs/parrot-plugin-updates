#!/bin/sh
# fuzz.sh ZIP [TRIALS] -- lib/avgdvg against MAME 0.288's own avgdvg.cpp
# (fuzz.c), on random vector memory, every type. MAME_SRC is a copy of
# MAME's source with src/devices/video/avgdvg.* in it (tools/mame-src.sh
# get 'src/devices/video/avgdvg*'); the shim stands in for the rest of
# MAME. ZIP is a set with the DVG's PROM, 034602-01.c8 (asteroid.zip or
# astdelux.zip), read and never kept. TRIALS default 2100.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../../.." && pwd)
zip=${1:?usage: fuzz.sh astdelux.zip [trials]}
[ -n "$MAME_SRC" ] || { echo "fuzz.sh: MAME_SRC is the folder with MAME's source (tools/mame-src.sh get 'src/devices/video/avgdvg*')" >&2; exit 2; }
src=$MAME_SRC
work=$(mktemp -d "${TMPDIR:-/tmp}/avgdvg-fuzz.XXXXXX")
trap 'rm -rf "$work"' EXIT
unzip -p "$zip" 034602-01.c8 > "$work/dvg.prom"
c++ -std=c++17 -O2 -w -I"$here/shim" -I"$src/src/devices/video" -c "$here/mamevg.cpp" -o "$work/mamevg.o"
cc -std=c11 -O2 -Wall -Wextra -I"$kit/lib" -I"$here" -c "$here/fuzz.c" -o "$work/fuzz.o"
cc -std=c11 -O2 -Wall -Wextra -I"$kit/lib" -c "$kit/lib/avgdvg/avgdvg.c" -o "$work/avgdvg.o"
c++ "$work/fuzz.o" "$work/avgdvg.o" "$work/mamevg.o" -o "$work/fuzz"
"$work/fuzz" "$work/dvg.prom" "${2:-2100}"
