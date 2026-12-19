#!/bin/sh
# lib/wsg/proof/prove.sh -- lib/wsg against MAME 0.288 and the Mappy plugin
# (README.md, "How it was proven").
#
#   prove.sh GAME [probe]   GAME: galaga (3-voice), mspacman (3-voice and
#                           its enable), mappy (15XX), rthunder (CUS30).
#                           MAME plays it (a coin, a start, the fire button)
#                           with wsglog.lua logging the chip's writes and
#                           its own samples; cmpwsg checks lib/wsg makes
#                           the same samples. "probe": wsglog.lua's own
#                           pokes too (the enable, the wave RAM, register 5,
#                           while the game sounds).
#   prove.sh mpsnd          the Mappy plugin's src/mpsnd.c and lib/wsg on
#                           the same board (its test/mp/mp_host.c), the
#                           attract mode and a game its bot plays, sum for
#                           sum and sample for sample
#   prove.sh bench GAME     what it costs the M33 (tools/armcount), from
#                           an earlier "prove.sh GAME"'s log
#
# ROMS is a folder with MAME's GAME.zip sets; MAPPY_REPO the Mappy plugin
# (parrot-plugin-mappy); ARM_PY a Python with tools/armcount's needs
# (docs/testing.md). MAME runs headless, from a copy of the set under
# WSG_WORK (default $TMPDIR/wsg-proof), where everything goes; WSG_SECONDS
# of machine time (default 120). Neither ROMs nor anything made from them
# goes in the kit.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../../.." && pwd)
work=${WSG_WORK:-${TMPDIR:-/tmp}/wsg-proof}
mame=${MAME:-mame}
cc=${CC:-cc}
mkdir -p "$work"

game_args() {   # type clock prom latch coin-frame
    case $1 in
        galaga) echo "3voice 96000 prom-1.1d 0 300" ;;
        mspacman) echo "3voice 96000 82s126.1m 1 300" ;;
        mappy) echo "15xx 24000 mp1-3.3m 1 300" ;;
        rthunder) echo "cus30 24000 - 0 1500" ;;
        *) echo "prove.sh: galaga, mspacman, mappy or rthunder" >&2; exit 2 ;;
    esac
}

case ${1:-} in
mpsnd)
    mp=${MAPPY_REPO:?MAPPY_REPO is the Mappy plugin}
    zip=${ROMS:?ROMS is the folder with mappy.zip}/mappy.zip
    out="$work/mpsnd"
    rm -rf "${out:?}"; mkdir -p "$out/set"
    unzip -o -q "$zip" -d "$out/set"
    # mp_host's 48 kHz sums, or (mp_host_pcm.c) the cart's samples instead
    python3 -I - "$mp/test/mp/mp_host.c" "$out/mp_host_pcm.c" <<'EOF'
import sys
s = open(sys.argv[1]).read()
a = '''		while (mpsnd_tick() + 4 <= now) {
			double s = mpsnd_run(4) / 1024.0 / 4.0 * 32768.0;'''
assert a in s, "mp_host.c's sound loop has changed"
s = s.replace(a, '''		while (mpsnd_tick() + 40 <= now) {
			int16_t a; mpsnd_pcm(&a, 1); shim_pcm(a);
			double s = a;''')
s = s.replace('#include "mpsnd.h"', '#include "mpsnd.h"\nvoid shim_pcm(int16_t a);')
open(sys.argv[2], 'w').write(s)
EOF
    inc="-I$mp/src -I$mp/lib -I$mp/test/mp"
    # shellcheck disable=SC2086
    $cc -O2 -w $inc -Dmpsnd_init=orig_mpsnd_init -Dmpsnd_run=orig_mpsnd_run -Dmp_snd_write=orig_snd_write \
        -Dmp_snd_enable=orig_snd_enable -c "$mp/src/mpsnd.c" -o "$out/mpsnd.o"
    $cc -O2 -Wall -Wextra -I"$kit/lib" -c "$here/mappy_shim.c" -o "$out/shim.o"
    $cc -O2 -Wall -Wextra -I"$kit/lib" -c "$kit/lib/wsg/wsg.c" -o "$out/wsg.o"
    for v in run pcm; do
        src="$mp/test/mp/mp_host.c"; [ $v = pcm ] && src="$out/mp_host_pcm.c"
        # shellcheck disable=SC2086
        $cc -O2 -w $inc -o "$out/host_$v" "$src" "$mp/src/mp.c" "$out/mpsnd.o" "$out/shim.o" "$out/wsg.o" -lm
    done
    printf '1000 coins 01\n1006 coins 00\n1060 buttons 04\n1066 buttons 00\n' > "$out/start.txt"
    for v in run pcm; do
        for run in attract game; do
            set --
            [ $run = game ] && set -- -script "$out/start.txt" -bot 1120
            frames=3600; [ $run = game ] && frames=7800
            echo "== $v, $run"
            "$out/host_$v" "$out/set" -frames $frames "$@" >/dev/null 2>"$out/$v-$run.txt" || { cat "$out/$v-$run.txt"; exit 1; }
            grep mappy_shim "$out/$v-$run.txt"
        done
    done
    ;;
bench)
    g=${2:?prove.sh bench GAME}
    set -- $(game_args "$g")
    in="$work/$g"
    [ -f "$in/log.txt" ] || { echo "prove.sh: prove.sh $g first" >&2; exit 2; }
    prom=-; [ "$3" != - ] && prom="$in/$3"
    case $1 in 3voice) tn=0 ;; 15xx) tn=1 ;; *) tn=2 ;; esac     # wsg.h's WSG_3VOICE, WSG_15XX, WSG_CUS30
    lists=$(python3 -I "$here/mkbench.py" "$in/log.txt" "$in/samples.f32" "$prom" $tn "$2" "$4" 10 "$in/bench.bin")
    from=${lists% *}; to=${lists#* }
    for o in O2 O3; do
        "$kit/tools/armcount/build.sh" "$in/bench-$o.elf" "$here/bench.c" "$kit/lib/wsg/wsg.c" -- -$o -DPICO_ON_DEVICE=1
        echo "== -$o"
        "${ARM_PY:-python3}" "$kit/tools/armcount/armcount.py" "$in/bench-$o.elf" --load bench_data="$in/bench.bin" \
            --lists "$to" --from "$from" --profile
    done
    ;;
*)
    g=${1:?prove.sh GAME [probe] (or mpsnd, or bench GAME)}
    set -- $(game_args "$g") "${2:-}"
    zip=${ROMS:?ROMS is the folder with the MAME sets}/$g.zip
    out="$work/$g"
    rm -rf "${out:?}"; mkdir -p "$out/roms"
    cp "$zip" "$out/roms/"
    prom=-
    if [ "$3" != - ]; then unzip -o -q "$zip" "$3" -d "$out"; prom="$out/$3"; fi
    probe=0; [ "$6" = probe ] && probe=1
    (cd "$out" && WSG_OUT="$out" WSG_COIN="$5" WSG_PROBE=$probe SDL_VIDEODRIVER=dummy "$mame" "$g" -rompath "$out/roms" \
        -video none -videodriver dummy -window -nomaximize -sound none -nothrottle -skip_gameinfo \
        -seconds_to_run "${WSG_SECONDS:-120}" -autoboot_script "$here/wsglog.lua" 2>&1 | grep wsglog)
    $cc -O2 -Wall -Wextra -I"$kit/lib" -o "$out/cmpwsg" "$here/cmpwsg.c" "$kit/lib/wsg/wsg.c" -lm
    "$out/cmpwsg" "$1" "$2" "$prom" "$4" "$out/log.txt" "$out/samples.f32"
    ;;
esac
