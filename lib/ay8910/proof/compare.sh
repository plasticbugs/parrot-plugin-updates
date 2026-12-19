#!/bin/sh
# lib/ay8910/proof/compare.sh GAME [SECONDS] -- lib/ay8910 against MAME
# 0.288, sample for sample. MAME plays GAME headless (a coin, a start, then
# the button and the stick now and then), aytap.lua logs every AY write
# with its time and saves each AY's stream; replay.c makes the same writes
# into lib/ay8910 and checks each sample (ay8910_tick) and each run of 31
# (ay8910_run) against MAME's. GAME is junglek (four AYs, three with one
# output), popeye (the resistor output) or timeplt (two AYs).
#   AY_ROMS  the set's zip (never put one in the repo)
#   AY_WORK  where everything goes (default $TMPDIR/ay8910-proof)
#   AY_SMALL 1: the single-output chips with the small table (table3d_small)
# It prints a line a chip and exits 0 when every sample matched.
set -e
here=$(cd "$(dirname "$0")" && pwd)
lib=$(cd "$here/../.." && pwd)
game=${1:?usage: compare.sh junglek|popeye|timeplt [SECONDS]}
secs=${2:-60}
roms=${AY_ROMS:?AY_ROMS is the zip of the set}
work=${AY_WORK:-${TMPDIR:-/tmp}/ay8910-proof}/$game
rm -rf "$work"
mkdir -p "$work/roms" "$work/hook"
cp "$roms" "$work/roms/$game.zip"
cc -std=c11 -O2 -Wall -Wextra -DAY8910_SMALL_3D=1 -I"$lib" "$here/replay.c" "$lib/ay8910/ay8910.c" -o "$work/replay" -lm

# presses SYSPORT COIN START PORT BUTTON RIGHT LEFT: aytap.lua's AY_INPUTS
presses() {
    p="300:$1:$2:8,420:$1:$3:8"
    f=600
    while [ "$f" -lt $((secs * 60)) ]; do
        p="$p,$f:$4:$5:10"
        case $((f % 300)) in
            0) p="$p,$f:$4:$6:120" ;;
            150) p="$p,$f:$4:$7:120" ;;
        esac
        f=$((f + 30))
    done
    echo "$p"
}

gate=
case $game in
junglek)
    taps=":audiocpu:program:4800:4fff:S,:maincpu:program:d400:d4ff:M,:maincpu:program:d50e:d50e:B"
    devices=":ay1,:ay2,:ay3,:ay4"
    # MAME's ay1 on the main CPU at d40e/d40f (mirrored every 0x10), ay2-4
    # on the sound CPU at 4800-4807 (mirrored); d50e bit 1 the sound gate
    chips="ay1:ay:01:1500000:0:M:0f:0e:0f:0f ay2:ay:02:1500000:0:S:07:00:07:01 ay3:ay:02:1500000:0:S:07:02:07:03 ay4:ay:02:1500000:0:S:05:04:05:05"
    gate="-gate B:d50e:1"
    inputs=$(presses IN2 "Coin 1" "1 Player Start" IN0 "P1 Button 1" "P1 Right" "P1 Left") ;;
popeye)
    taps=":maincpu:io:00:01:P"
    devices=":aysnd"
    chips="aysnd:ay:08:2000000:2000:P:ff:00:ff:01"
    inputs=$(presses SYSTEM "Coin 1" "1 Player Start" P1 "P1 Button 1" "P1 Right" "P1 Left") ;;
timeplt)
    taps=":timeplt_audio:tpsound:program:4000:7fff:S"
    devices=":timeplt_audio:ay1,:timeplt_audio:ay2"
    chips="ay1:ay:01:1789772:0:S:f000:5000:f000:4000 ay2:ay:01:1789772:0:S:f000:7000:f000:6000"
    inputs=$(presses IN0 "Coin 1" "1 Player Start" IN1 "P1 Button 1" "P1 Right" "P1 Left") ;;
*)
    echo "compare.sh: which game is $game?" >&2
    exit 2 ;;
esac

# MAME headless, as always: no window, no Space taken
SDL_VIDEODRIVER=dummy AY_LOG="$work/ay.log" AY_HOOK="$work/hook" AY_DEVICES="$devices" AY_TAPS="$taps" AY_INPUTS="$inputs" \
    mame "$game" -noreadconfig -rompath "$work/roms" -video none -videodriver dummy -window -nomaximize -sound none \
    -nothrottle -skip_gameinfo -seconds_to_run "$secs" -autoboot_script "$here/aytap.lua" \
    -nvram_directory "$work/nv" -cfg_directory "$work/cfg" -snapshot_directory "$work/snap" > "$work/mame.txt" 2>&1 ||
    { cat "$work/mame.txt" >&2; exit 1; }
# shellcheck disable=SC2086
"$work/replay" "$work/ay.log" "$work/hook" $gate ${AY_SMALL:+-small} $chips
