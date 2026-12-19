#!/bin/sh
# test/clock.sh -- the bus loops at 150, 200 and 250 MHz (CLOCK.md).
# Builds test/busloop for each clock (cvfserve.S, cvframes.c's loop and
# cvkernel.c's, their counts for that clock) and runs each in the
# simulators at its clock: every byte right, every select and report taken
# once, no false RESET. A clock's runs go side by side. Needs the pico-sdk
# (PICO_SDK_PATH, or $HOME/pico-sdk). Output in $TMPDIR/sdk-clock. About
# 15 minutes.
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/sdk-clock
sdk=${PICO_SDK_PATH:-$HOME/pico-sdk}
mkdir -p "$out"
for mhz in 150 200 250; do
    for old in OFF ON; do
        b="$out/b$mhz-$old"
        [ -f "$b/build.ninja" ] || cmake -S "$here/busloop" -B "$b" -G Ninja -DPICO_SDK_PATH="$sdk" \
            -DBUS_MHZ=$mhz -DOLD_LOOP=$old > "$b.log" 2>&1
        ninja -C "$b" >> "$b.log" 2>&1 || { tail -20 "$b.log"; exit 1; }
    done
done
sim() {                # sim NAME SIMULATOR ELF MHZ ARGS: in the background, its output in NAME.txt
    ( python3 -I "$here/$2" "$3" --mhz "$4" --quiet $5 > "$out/$1.txt" 2>&1 || echo "$2 $3 at $4 MHz $5" > "$out/$1.failed" ) &
}
rm -f "$out"/*.failed
for mhz in 150 200 250; do
    new="$out/b$mhz-OFF/frames.elf" old="$out/b$mhz-ON/frames.elf" screen="$out/b$mhz-OFF/screen.elf"
    sim new-$mhz cvframes_sim.py "$new" $mhz "--frames 4 --seeds 2"
    sim new-$mhz-bounce cvframes_sim.py "$new" $mhz "--frames 4 --seeds 2 --bounce"
    sim new-$mhz-early cvframes_sim.py "$new" $mhz "--frames 4 --seeds 1 --model early"
    sim new-$mhz-slow cvframes_sim.py "$new" $mhz "--frames 4 --seed 10 --model slow"
    sim old-$mhz cvframes_sim.py "$old" $mhz "--frames 4 --seeds 2"
    sim old-$mhz-slow cvframes_sim.py "$old" $mhz "--frames 4 --seed 10 --model slow"
    sim screen-$mhz cvkernel_sim.py "$screen" $mhz "--ops 4000 --seeds 2"
    sim screen-$mhz-early cvkernel_sim.py "$screen" $mhz "--ops 4000 --seeds 2 --model early"
    sim screen-$mhz-slow cvkernel_sim.py "$screen" $mhz "--ops 3000 --seed 10 --model slow"
    wait
done
cat "$out"/new-*.txt "$out"/old-*.txt "$out"/screen-*.txt | grep ' MHz, '
if ls "$out"/*.failed > /dev/null 2>&1; then
    for f in "$out"/*.failed; do echo "clock.sh: FAILED: $(cat "$f")"; done
    exit 1
fi
echo "clock.sh: ok"
