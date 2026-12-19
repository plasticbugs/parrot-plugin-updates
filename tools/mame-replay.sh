#!/bin/sh
# tools/mame-replay.sh LISTS.bin OUT_DIR [SECONDS]
#
# Plays the lists a plugin sent (test/host/host.c's lists.bin) to the SDK's
# real Z80 kernel on MAME's ColecoVision, and leaves the TV's picture in
# OUT_DIR/mame.png (as MAME snapshots it, borders and all) and, cropped to
# the console's 256x192, in OUT_DIR/mame-256x192.png.
#
# Needs mame, sjasmplus, python3 and the ColecoVision BIOS where MAME looks
# for it (MAME_ROMPATH=dir, holding coleco.zip; tools/mame/bios.sh says what
# it is). Without it, this says what's missing and exits 1.
#
# MAME_WAV=FILE.wav records the sound as well (MAME's -wavwrite, which works
# with -sound none), for tools/wavlevel.py to measure against a cartridge's.
# A frame plugin's sound is in its lists. A screen plugin's is in sound.bin,
# which test/host/host.c writes beside lists.bin. With MAME_WAV, MAME plays
# that to the kernel too, at its times, and runs until it ends (so give
# SECONDS enough for the whole run). tools/loudness.sh does all of this.
#
# SECONDS (60 by default) is MAME's limit, in the console's time: the lists
# take as long in MAME as they did in the model. When it runs out before
# the last list, this says so and exits 1.
#
# MAME runs headless, always: no window, no sound, as fast as it goes, and a
# time limit so it can't hang. Never run it another way from this kit.
set -e
kit=$(cd "$(dirname "$0")/.." && pwd)
lists=${1:?usage: tools/mame-replay.sh LISTS.bin OUT_DIR [SECONDS]}
out=${2:?usage: tools/mame-replay.sh LISTS.bin OUT_DIR [SECONDS]}
mkdir -p "$out/mame"
out=$(cd "$out" && pwd)
lists=$(cd "$(dirname "$lists")" && pwd)/$(basename "$lists")
sdk=$kit/sdk
command -v sjasmplus >/dev/null 2>&1 || { echo "mame-replay: sjasmplus isn't installed (it builds the kernel MAME runs)" >&2; exit 1; }

# the kernel the lists are for: its first record says ('K' the screen kernel, 'F' the frame kernel,
# and for 'F' a second byte of 1 when the plugin has CONTROLLER2: the kernel that reads controller 2)
if [ "$(head -c 1 "$lists")" = F ]; then
    define=
    [ "$(head -c 2 "$lists" | tail -c 1 | od -An -tu1 | tr -d ' ')" = 1 ] && define=-DCONTROLLER2
    (cd "$out/mame" && sjasmplus --nologo $define "$sdk/gbcv/kernel/gbkernel.asm" >/dev/null 2>&1)
    cart=$out/mame/gbkernel.bin
else
    (cd "$out/mame" && sjasmplus --nologo "$sdk/firmware/revc/midihello/midihello.asm" >/dev/null 2>&1)
    cart=$out/mame/mhkernel.bin
    # the screen kernel's sound: the mailbox's changes, beside the lists
    [ -n "$MAME_WAV" ] && [ -f "$(dirname "$lists")/sound.bin" ] && sound=$(dirname "$lists")/sound.bin
fi
rm -f "$out/mame/snap.png"
PC_LISTS=$lists PC_SOUND=${sound:-} SDL_VIDEODRIVER=dummy mame coleco ${MAME_ROMPATH:+-rompath "$MAME_ROMPATH"} -cart "$cart" \
    -video none -videodriver dummy -window -nomaximize -sound none \
    -nothrottle -frameskip 0 -skip_gameinfo -seconds_to_run "${3:-60}" \
    -snapshot_directory "$out/mame" -snapname snap \
    -cfg_directory "$out/mame/cfg" -nvram_directory "$out/mame/nvram" ${MAME_WAV:+-wavwrite "$MAME_WAV"} \
    -autoboot_script "$kit/tools/mame/replay.lua" | grep '^replay:' | tee "$out/mame/replay.txt" || true
if [ -f "$out/mame/snap.png" ] && ! grep -q 'lists run' "$out/mame/replay.txt"; then
    # (MAME snapshots the screen when -seconds_to_run ends: a picture from the middle of the run)
    echo "mame-replay: MAME's ${3:-60} s ran out before the lists did: give it more (SECONDS, the third argument, or PC_MAME_SECONDS in test/run.sh)" >&2
    exit 1
fi
if [ ! -f "$out/mame/snap.png" ]; then       # (the BIOS asked about only now, so a good run doesn't wait for it)
    . "$kit/tools/mame/bios.sh"
    if bios_check; then echo "mame-replay: MAME took no snapshot (it has the BIOS: what it printed above says why)" >&2
    else printf 'mame-replay: %s\n' "$bios_why" >&2; fi
    exit 1
fi
cp "$out/mame/snap.png" "$out/mame.png"
python3 -I "$kit/tools/png256.py" crop "$out/mame.png" "$out/mame-256x192.png"
