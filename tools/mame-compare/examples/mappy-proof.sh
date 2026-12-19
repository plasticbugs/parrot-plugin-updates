#!/bin/sh
# mappy-proof.sh MAPPY_REPO [attract|game] -- the harness against the Mappy
# plugin's own compare (README.md "How it was proven").
#
# 1. The Mappy plugin's test/mp/compare.sh, as it is: it builds its mp_host
#    under the work folder, runs it (game: its bot plays and the inputs are
#    recorded as a script) and MAME with its own mpdump.lua, and compares.
# 2. mame-dump.sh with examples/mappy.desc and the same script: MAME again,
#    through this folder's dump.lua.
# 3. compare.py on the new MAME dump and mp_host's, and tapcheck.py on the
#    15XX's registers.
# 4. The two MAME dumps and pictures must be the same bytes, and the two
#    compares must say the same (compare.py adds a register's name to its
#    line; that is taken off first).
#
# MP_ROMS is the mappy.zip. Everything goes under MC_WORK (default
# $TMPDIR/mame-compare-mappy); nothing in the Mappy repo changes. MAME runs
# headless (both scripts pass the full set of flags and a time limit).
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "${1:?usage: mappy-proof.sh MAPPY_REPO [attract|game]}" && pwd)
name=${2:-attract}
case $name in
attract) frames=3600 ;;
game) frames=7800 ;;
*) echo "mappy-proof.sh: attract or game" >&2; exit 2 ;;
esac
: "${MP_ROMS:?MP_ROMS is the mappy.zip}"
work=${MC_WORK:-${TMPDIR:-/tmp}/mame-compare-mappy}
mkdir -p "$work"
ref=$work/mappy/compare-$name
out=$work/$name

echo "== 1. Mappy's test/mp/compare.sh $name"
set +e
MP_WORK=$work/mappy sh "$repo/test/mp/compare.sh" "$name" > "$work/$name-mappy.txt" 2>&1
ref_status=$?
set -e
sed -n '/^frames compared/,$p' "$work/$name-mappy.txt"
echo "(exit $ref_status)"

echo "== 2. mame-dump.sh examples/mappy.desc"
"$here/../mame-dump.sh" "$here/mappy.desc" "$out" -roms "$MP_ROMS" -frames "$frames" -script "$ref/script.txt"

echo "== 3. compare.py and tapcheck.py"
set +e
python3 -I "$here/../compare.py" "$here/mappy.desc" "$out/mame.dump" "$ref/model.dump" "$out/mame.pix" "$ref/model.pix" \
    > "$work/$name-harness.txt"
status=$?
set -e
cat "$work/$name-harness.txt"
echo "(exit $status)"
python3 -I "$here/../tapcheck.py" "$here/mappy.desc" "$out/mame.dump" "$out/mame.taps" 15XX snd_sub=0x4000

echo "== 4. the same?"
same=1
cmp "$out/mame.dump" "$ref/mame.dump" && echo "MAME's dumps: the same bytes ($(wc -c < "$out/mame.dump" | tr -d ' '))" || same=0
cmp "$out/mame.pix" "$ref/mame.pix" && echo "MAME's pictures: the same bytes" || same=0
sed -n '/^frames compared/,$p' "$work/$name-mappy.txt" > "$work/$name-a.txt"
sed 's/ \[[^]]*\]$//' "$work/$name-harness.txt" > "$work/$name-b.txt"
if diff "$work/$name-a.txt" "$work/$name-b.txt"; then echo "the compares: the same lines"; else same=0; fi
[ "$status" = "$ref_status" ] && echo "the exit status: the same ($status)" || same=0
[ $same = 1 ] && echo "mappy-proof.sh $name: the harness gives Mappy's result" || { echo "mappy-proof.sh $name: they differ"; exit 1; }
