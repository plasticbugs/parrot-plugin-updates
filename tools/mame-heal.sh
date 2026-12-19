#!/bin/sh
# tools/mame-heal.sh LISTS.bin OUT_DIR [HIT_AT]
#
# Does the console's picture put itself right after a byte read wrong off
# the cart's bus? The lists a run of the models sent (test/host/host.c's
# lists.bin, from a frame plugin, its lists back to back or plain) play
# twice on MAME's ColecoVision with the SDK's frame kernel
# (tools/mame/heal.lua):
#
#   clean   as they were sent
#   hit     with what a misread byte does to the VDP at list HIT_AT
#           (default: 600 lists before the end): a green border (R7), the
#           pattern table moved (R4), sprites on at $1B00, and wrong names,
#           patterns and colours; and from 300 lists before that to the
#           hit, every third frame gets the last list again, as when the
#           plugin is late
#
# At the end the hit run's registers, patterns, names, $1B00 and colours
# must be the clean run's. It prints what differs and exits 1 if anything
# does. The registers are judged against the clean run's, not the
# kernel's, so a plugin that sets one itself passes (R1 = $E2 for
# lib/arcade's 16x16 sprites); it says which registers those are.
# lib/arcade's heal is one way to pass: arc_heal_list() with lists back
# to back, arc_screen_plain_list_heal() with plain lists
# (lib/arcade/README.md, "When the console misreads a byte").
#
# Needs mame, sjasmplus, python3 and the ColecoVision BIOS (MAME_ROMPATH,
# as tools/mame-replay.sh). MAME runs headless, always: no window, no
# sound, as fast as it goes, and a time limit.
set -e
kit=$(cd "$(dirname "$0")/.." && pwd)
lists=${1:?usage: tools/mame-heal.sh LISTS.bin OUT_DIR [HIT_AT]}
out=${2:?usage: tools/mame-heal.sh LISTS.bin OUT_DIR [HIT_AT]}
command -v sjasmplus >/dev/null 2>&1 || { echo "mame-heal: sjasmplus isn't installed (it builds the kernel MAME runs)" >&2; exit 1; }
[ "$(head -c 1 "$lists")" = F ] || { echo "mame-heal: $lists isn't a frame plugin's lists" >&2; exit 1; }
mkdir -p "$out/clean" "$out/hit" "$out/kernel"
out=$(cd "$out" && pwd)
lists=$(cd "$(dirname "$lists")" && pwd)/$(basename "$lists")
n=$(python3 -I -c 'import sys
d = open(sys.argv[1], "rb").read(); p = k = 0
while p + 9 <= len(d): p += 9 + (d[p + 3] | d[p + 4] << 8); k += 1
print(k)' "$lists")
hit=${3:-$((n - 600))}
[ "$hit" -gt 400 ] || { echo "mame-heal: $n lists: too few for a hit 600 before the end (run the models longer)" >&2; exit 1; }
define=
[ "$(head -c 2 "$lists" | tail -c 1 | od -An -tu1 | tr -d ' ')" = 1 ] && define=-DCONTROLLER2
(cd "$out/kernel" && sjasmplus --nologo $define "$kit/sdk/gbcv/kernel/gbkernel.asm" >/dev/null 2>&1)
secs=$((n / 60 + 60))

mame_run() {        # mame_run DIR [VAR=VALUE ...]
    dir=$1; shift
    env "$@" PC_LISTS="$lists" OUT="$dir" SDL_VIDEODRIVER=dummy mame coleco ${MAME_ROMPATH:+-rompath "$MAME_ROMPATH"} \
        -cart "$out/kernel/gbkernel.bin" \
        -video none -videodriver dummy -window -nomaximize -sound none \
        -nothrottle -frameskip 0 -skip_gameinfo -seconds_to_run "$secs" \
        -snapshot_directory "$dir" -cfg_directory "$dir/cfg" -nvram_directory "$dir/nvram" \
        -autoboot_script "$kit/tools/mame/heal.lua" 2>&1 | grep '^heal:' || true
}
rm -f "$out/clean/vram.bin" "$out/hit/vram.bin"
mame_run "$out/clean"
mame_run "$out/hit" HEAL_HIT="$hit" HEAL_RERUN="$((hit - 300)),$hit,3"
if [ ! -f "$out/clean/vram.bin" ] || [ ! -f "$out/hit/vram.bin" ]; then
    . "$kit/tools/mame/bios.sh"
    if bios_check; then echo "mame-heal: MAME left no video RAM (it has the BIOS: what it printed above says why)" >&2
    else printf 'mame-heal: %s\n' "$bios_why" >&2; fi
    exit 1
fi

python3 -I - "$out" <<'PY'
import sys
out = sys.argv[1]
clean = open(out + "/clean/vram.bin", "rb").read()
hit = open(out + "/hit/vram.bin", "rb").read()
regs = [int(x, 16) for x in open(out + "/hit/regs.txt").read().split()]
want = [int(x, 16) for x in open(out + "/clean/regs.txt").read().split()]
kernel = [0x02, 0xE0, 0x06, 0xFF, 0x03, 0x36, 0x07, 0x01]    # gbkernel.asm's, after its start
bad = 0
own = ["R%d = %02X" % (r, want[r]) for r in range(8) if want[r] != kernel[r]]
if own:
    print("heal: registers the plugin sets (the kernel's otherwise): " + ", ".join(own))
for r in range(8):
    if regs[r] != want[r]:
        print("heal: register %d is %02X, not %02X" % (r, regs[r], want[r])); bad += 1
for name, lo, hi in (("patterns", 0x0000, 0x1800), ("names", 0x1800, 0x1B00), ("sprites' end", 0x1B00, 0x1B01), ("colours", 0x2000, 0x3800)):
    diff = [a for a in range(lo, hi) if clean[a] != hit[a]]
    if diff:
        print("heal: %d bytes of the %s differ (first at $%04X: %02X, not %02X)" % (len(diff), name, diff[0], hit[diff[0]], clean[diff[0]]))
        bad += 1
print("heal: %s" % ("FAIL" if bad else "the hit run's registers and tables are the clean run's"))
sys.exit(1 if bad else 0)
PY
