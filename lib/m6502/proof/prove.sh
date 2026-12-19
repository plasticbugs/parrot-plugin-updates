#!/bin/sh
# prove.sh ZIP [FRAMES] -- the proof board (astdelux.c) against MAME 0.288's
# astdelux, headless (README.md "How it was proven"):
#   1. every instruction: MAME's debugger trace (A X Y P SP and total cycles
#      at each instruction, and where each frame ended) through a FIFO,
#      compared as it comes, with lib/avgdvg and MAME's own avgdvg.cpp side
#      by side (built from MAME_SRC: tools/mame-src.sh get
#      'src/devices/video/avgdvg*')
#   2. the frames' RAM and vector RAM, and the writes to the POKEY, the DVG
#      and the sound latches with their times (compare.py --strict), and the
#      POKEY's and the discrete sound's output, sample for sample (sound.lua):
#      the board as in 1, and again with the game's wait loops skipped
#      (-idle), which also mixes those two streams as MAME does (-mix)
#   3. the cart's samples (the board built as the cart has it: the graph in
#      floats, -pcm) against that mix and against MAME's -wavwrite, through
#      tools/samplecmp.py
# ZIP is MAME's astdelux.zip (rev 3), read and never kept. FRAMES default 3000.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../../.." && pwd)
mc=$kit/tools/mame-compare
zip=${1:?usage: prove.sh astdelux.zip [frames]}
frames=${2:-3000}
[ -n "$MAME_SRC" ] || { echo "prove.sh: MAME_SRC is the folder with MAME's source (tools/mame-src.sh get 'src/devices/video/avgdvg*')" >&2; exit 2; }
src=$MAME_SRC
case $zip in /*) ;; *) zip=$(pwd)/$zip ;; esac
work=$(mktemp -d "${TMPDIR:-/tmp}/astdelux-proof.XXXXXX")
mame=
trap '[ -z "$mame" ] || kill $mame 2>/dev/null; rm -rf "$work"' EXIT

# the board, with MAME's avgdvg.cpp beside lib/avgdvg (the shim builds it)
p=$kit/lib/avgdvg/proof
c++ -std=c++17 -O2 -w -I"$p/shim" -I"$src/src/devices/video" -c "$p/mamevg.cpp" -o "$work/mamevg.o"
for f in "$here/astdelux.c" "$kit/lib/pokey/pokey.c" "$kit/lib/avgdvg/avgdvg.c"; do
    cc -std=c11 -O2 -Wall -Wextra -DWITH_MAMEVG -I"$kit/lib" -I"$mc" -c "$f" -o "$work/$(basename "$f" .c).o"
done
c++ "$work/astdelux.o" "$work/pokey.o" "$work/avgdvg.o" "$work/mamevg.o" -o "$work/astdelux"
# and as the cart has it (the discrete graph in floats), for its samples
cc -std=c11 -O2 -Wall -Wextra -DDISCRETE_FLOAT -I"$kit/lib" -I"$mc" "$here/astdelux.c" "$kit/lib/pokey/pokey.c" \
    "$kit/lib/avgdvg/avgdvg.c" -lm -o "$work/astdelux-cart"

# 1. the trace, through a FIFO: nothing is kept
mkdir "$work/trace"
mkfifo "$work/trace/trace-maincpu.txt"
(cd "$work/trace" && MC_TRACE="$mc/trace.lua" MC_TRACE_CPUS=":maincpu=A:1,X:1,Y:1,P:1,SP:2,totalcycles:4" MC_TRACE_FROM=0 \
    "$mc/mame-dump.sh" "$here/astdelux.desc" "$work/trace/dump" -roms "$zip" -frames "$frames" \
    -script "$here/script.txt" -debug > "$work/trace.log" 2>&1) &
mame=$!
status=0
"$work/astdelux" -roms "$zip" -frames "$frames" -script "$here/script.txt" -trace "$work/trace/trace-maincpu.txt" -mamevg || status=1
wait $mame || { [ $status = 1 ] || { echo "prove.sh: MAME's trace run failed:"; cat "$work/trace.log"; status=1; }; }
mame=

# 2. the frames, the writes and the sound's samples
mkdir "$work/snd"
MC_SOUND=":pokey=$work/snd/pokey.f32,:discrete=$work/snd/discrete.f32" MC_TRACE="$here/sound.lua" \
    "$mc/mame-dump.sh" "$here/astdelux.desc" "$work/snd" -roms "$zip" -frames "$frames" -script "$here/script.txt" \
    -wav "$work/snd/mame.wav" > /dev/null
# the board as above, then with its wait loops skipped (-idle, as on the cart)
for idle in "" -idle; do
    echo "the board${idle:+ with $idle}:"
    "$work/astdelux" -roms "$zip" -frames "$frames" -script "$here/script.txt" -dump "$work/snd/model.dump" \
        -taps "$work/snd/model.taps" -pokey "$work/snd/pokey.f32" -discrete "$work/snd/discrete.f32" \
        ${idle:+-mix "$work/snd/mix.f32"} $idle || status=1
    python3 "$mc/compare.py" "$here/astdelux.desc" "$work/snd/mame.dump" "$work/snd/model.dump" \
        --taps "$work/snd/mame.taps" "$work/snd/model.taps" --strict || status=1
done
rm -f "$work/snd/pokey.f32"

# 3. the cart's samples against MAME's two streams mixed, and against what MAME
# plays (its resampler, and its clipping: the mix rests near full scale)
"$work/astdelux-cart" -roms "$zip" -frames "$frames" -script "$here/script.txt" -idle -pcm "$work/snd/cart.s16" > /dev/null || status=1
echo "the cart's samples against MAME's mix:"
python3 -I "$kit/tools/samplecmp.py" "$work/snd/mix.f32@48000" "$work/snd/cart.s16" --min-corr 0.99 || status=1
echo "the cart's samples against MAME's -wavwrite:"
python3 -I "$kit/tools/samplecmp.py" "$work/snd/mame.wav" "$work/snd/cart.s16" --min-corr 0.97 || status=1
[ $status = 0 ] && echo "prove.sh: passed, $frames frames" || echo "prove.sh: FAILED"
exit $status
