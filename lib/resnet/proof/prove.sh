#!/bin/sh
# lib/resnet/proof/prove.sh -- lib/resnet against MAME 0.288 (README.md,
# "How it was checked").
#
#   prove.sh nets       MAME's own resnet.cpp, built from MAME_SRC (the
#                       folder tools/mame-src.sh makes) with stub/emu.h,
#                       and lib/resnet on the same networks (cmpnet.c):
#                       the boards' and 20,000 random ones, bit for bit
#   prove.sh palette    MAME runs Jungle King (taitosj) headless, with
#                       paltap.lua printing its palette RAM and pens;
#                       cmppal.c makes the pens with lib/resnet, pen for
#                       pen. ROMS is a folder with MAME's junglek.zip.
#
# Everything goes under RESNET_WORK (default $TMPDIR/resnet-proof),
# MAME's set copied there. Neither ROMs nor anything made from them goes
# in the kit.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../../.." && pwd)
work=${RESNET_WORK:-${TMPDIR:-/tmp}/resnet-proof}
mame=${MAME:-mame}
cc=${CC:-cc}
cxx=${CXX:-c++}
mkdir -p "$work"
warn="-Wall -Wextra -Werror"

case ${1:-} in
nets)
    src=${MAME_SRC:?MAME_SRC is the MAME source folder from tools/mame-src.sh}
    [ -f "$src/src/emu/video/resnet.cpp" ] || { echo "prove.sh: no src/emu/video/resnet.cpp in MAME_SRC" >&2; exit 2; }
    # shellcheck disable=SC2086
    $cxx -std=c++17 -O2 -w -I"$here/stub" -c "$src/src/emu/video/resnet.cpp" -o "$work/mame_resnet.o"
    # shellcheck disable=SC2086
    $cxx -std=c++17 -O2 $warn -I"$here/stub" -I"$src/src/emu" -c "$here/mameside.cpp" -o "$work/mameside.o"
    # shellcheck disable=SC2086
    $cc -std=c11 -O2 $warn -I"$kit/lib" -c "$here/cmpnet.c" -o "$work/cmpnet.o"
    # shellcheck disable=SC2086
    $cc -std=c11 -O2 $warn -I"$kit/lib" -c "$kit/lib/resnet/resnet.c" -o "$work/resnet.o"
    $cxx "$work/cmpnet.o" "$work/resnet.o" "$work/mameside.o" "$work/mame_resnet.o" -o "$work/cmpnet"
    "$work/cmpnet"
    ;;
palette)
    zip=${ROMS:?ROMS is the folder with junglek.zip}/junglek.zip
    out="$work/palette"
    rm -rf "${out:?}"; mkdir -p "$out/roms"
    cp "$zip" "$out/roms/"
    # shellcheck disable=SC2086
    $cc -std=c11 -O2 $warn -I"$kit/lib" "$here/cmppal.c" "$kit/lib/resnet/resnet.c" -o "$out/cmppal"
    (cd "$out" && SDL_VIDEODRIVER=dummy "$mame" junglek -rompath "$out/roms" \
        -video none -videodriver dummy -window -nomaximize -sound none -nothrottle -skip_gameinfo \
        -nvram_directory "$out/nvram" -cfg_directory "$out/cfg" \
        -seconds_to_run "${RESNET_SECONDS:-400}" -autoboot_script "$here/paltap.lua" > "$out/pal.log" 2>&1)
    "$out/cmppal" < "$out/pal.log"
    ;;
*)
    echo "prove.sh: nets or palette" >&2
    exit 2
    ;;
esac
