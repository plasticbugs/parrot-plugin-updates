#!/bin/sh
# lib/namco/proof/prove.sh -- lib/namco and lib/mb88 against MAME 0.288
# (lib/namco/README.md, "How it was proven"): Galaga's and Dig Dug's
# boards on the kit's libs (board.c), frame by frame, and the custom
# chips' MCUs instruction by instruction.
#
#   prove.sh [galaga|digdug]...   (default: both)
#
# For each game:
#   1. power on, 3600 frames (the self-test and the attract mode)
#   2. play.txt, 10800 frames (a coin, a start, a game played badly);
#      then the same with the Z80s' wait loops and LDIRs taken whole
#      (board -idle), which must make the same dump byte for byte
#   3. the 51XX's and the 54XX's (Galaga) or 53XX's (Dig Dug)
#      instructions, MAME's debugger trace against board.c's, for the
#      frames the chips leave reset in (the 51XX's serial clock runs
#      then) and the frames a coin goes in
#
# ROMS is a folder with MAME's galaga.zip and digdug.zip, or GALAGA_ZIP and
# DIGDUG_ZIP name each set. MAME runs headless through tools/mame-compare.
# Everything goes under NAMCO_WORK (default $TMPDIR/namco-proof). Neither
# ROMs nor anything made from them goes in the kit.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../../.." && pwd)
mc=$kit/tools/mame-compare
work=${NAMCO_WORK:-${TMPDIR:-/tmp}/namco-proof}
cc=${CC:-cc}
mkdir -p "$work"
[ $# -gt 0 ] || set -- galaga digdug

flags="-std=c11 -O2 -Wall -Wextra -Wno-missing-field-initializers -I$kit/lib -I$mc -DNAMCO_TRACE"
# shellcheck disable=SC2086
$cc $flags "$here/board.c" "$kit/lib/namco/namco.c" -o "$work/board"
# for the traces, without lib/namco's 51XX wait skip (its turns aren't traced)
# shellcheck disable=SC2086
$cc $flags -DNAMCO_NO_IDLE "$here/board.c" "$kit/lib/namco/namco.c" -o "$work/board-trace"

fail=0
check() {       # what, then the command
    what=$1; shift
    if "$@" > "$work/check.txt" 2>&1; then echo "  ok    $what"
    else echo "  FAIL  $what"; sed 's/^/        /' "$work/check.txt"; fail=1; fi
}
# a trace without MAME's marks, each line to its first colon (the PC)
plain() { awk '!/^--/ && !/interrupted/ && NF' "$1" | cut -d: -f1; }

for g in "$@"; do
    case $g in
        galaga) zip=${GALAGA_ZIP:-${ROMS:?ROMS or GALAGA_ZIP: the sets}/galaga.zip}; start=698 x=54xx ;;
        digdug) zip=${DIGDUG_ZIP:-${ROMS:?ROMS or DIGDUG_ZIP: the sets}/digdug.zip}; start=307 x=53xx ;;
        *) echo "prove.sh: galaga or digdug, not $g" >&2; exit 2 ;;
    esac
    [ -f "$zip" ] || { echo "prove.sh: no $zip" >&2; exit 2; }
    out=$work/$g
    rm -rf "${out:?}"; mkdir -p "$out/set"
    unzip -o -q "$zip" -d "$out/set"
    desc=$here/$g.desc
    echo "== $g"

    "$mc/mame-dump.sh" "$desc" "$out/mame-on" -roms "$zip" -frames 3600 > "$out/mame-on.log" 2>&1
    mkdir -p "$out/on"
    "$work/board" $g "$out/set" "$out/on" -frames 3600 2> "$out/on.log"
    check "power on, 3600 frames" python3 -I "$mc/compare.py" "$desc" "$out/mame-on/mame.dump" "$out/on/model.dump" --strict

    "$mc/mame-dump.sh" "$desc" "$out/mame-play" -roms "$zip" -frames 10800 -script "$here/play.txt" > "$out/mame-play.log" 2>&1
    mkdir -p "$out/play" "$out/idle"
    "$work/board" $g "$out/set" "$out/play" -frames 10800 -script "$here/play.txt" 2> "$out/play.log"
    check "play.txt, 10800 frames" python3 -I "$mc/compare.py" "$desc" "$out/mame-play/mame.dump" "$out/play/model.dump" --strict
    "$work/board" $g "$out/set" "$out/idle" -frames 10800 -script "$here/play.txt" -idle 2> "$out/idle.log"
    check "the same with -idle ($(sed -n 's/.*Z80 loops \([0-9]*\).*/\1/p' "$out/idle.log") loops)" \
        cmp "$out/play/model.dump" "$out/idle/model.dump"

    regs=PA:1,A:1,X:1,Y:1,PIO:1,TH:1,TL:1
    for from in $start 1199; do
        to=$((from + 4))
        for chip in 51xx $x; do
            d=3; [ $chip = 51xx ] || d=4
            t=$out/trace-$chip-$from
            "$mc/mame-trace.sh" "$desc" "$t" -roms "$zip" -from $from -frames $to -script "$here/play.txt" \
                -cpu ":$chip:mcu=$regs" > "$t.log" 2>&1
            "$work/board-trace" $g "$out/set" "$t" -frames $((to + 1)) -script "$here/play.txt" -trace $d $from $to 2>> "$t.log"
            plain "$t/trace-$chip-mcu.txt" > "$t/mame.txt"
            plain "$t/model-trace.txt" > "$t/model.txt"
            check "$chip, frames $((from + 1)) to $to ($(wc -l < "$t/mame.txt" | tr -d ' ') instructions)" \
                cmp "$t/mame.txt" "$t/model.txt"
        done
    done
done
[ $fail = 0 ] && echo "prove.sh: all match" || { echo "prove.sh: a difference (above)"; exit 1; }
