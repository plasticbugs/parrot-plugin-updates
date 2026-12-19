#!/bin/sh
# tools/armcount/build.sh OUT.elf BENCH.c [MORE.c ...] [--hot HOT.c ...] [-- CFLAGS ...]
#
# A bench for tools/armcount/armcount.py: BENCH.c (start from
# tools/armcount/bench.c) and the plugin's files it calls, built for the
# cart's Cortex-M33 with the pico-sdk's flags, everything in SRAM. The
# plugin's own optimisation goes after --, the same as in its
# CMakeLists.txt (-O2 by default). The files after --hot are built as an
# emulator's are (-O3 -fno-data-sections, after the CFLAGS), the way the
# plugin's CMakeLists.txt sets them per file (porting.md, "Memory and the
# build"): give each file the flags it has on the cart, or the count is
# another build's. The SDK's folder, the kit's lib/ and tools/armcount
# (benchclock.h) are on the include path, and last tools/armcount/include,
# the two pico-sdk addresses the SDK's cvpsram.h needs, so a bench includes
# cvpsram.h as the plugin does (CVPSRAM_CACHED is 0x11000000 there too). It links the same C library as a plugin, the pico-sdk's: newlib in
# full (nosys.specs), not newlib-nano, whose memset and memcmp go a byte at
# a time and would make a plugin look slower than it is.
#
#   tools/armcount/build.sh /tmp/bench.elf test/bench.c src/roms.c lib/arcade/arc*.c \
#       sdk/firmware/revc/sdk/swzip.c --hot src/board.c src/video.c -- -Isrc -DZ80_COMPACT=1
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../.." && pwd)
sdk=$kit/sdk/firmware/revc/sdk
out=${1:?usage: tools/armcount/build.sh OUT.elf BENCH.c [MORE.c ...] [--hot HOT.c ...] [-- CFLAGS ...]}
shift
files= hot=
while [ $# -gt 0 ] && [ "$1" != -- ] && [ "$1" != --hot ]; do files="$files $1"; shift; done
if [ "$1" = --hot ]; then
    shift
    while [ $# -gt 0 ] && [ "$1" != -- ]; do hot="$hot $1"; shift; done
fi
[ "$1" = -- ] && shift
[ -n "$files" ] || { echo "build.sh: which bench? (tools/armcount/bench.c is one)" >&2; exit 2; }
# No -std, as the plugin's build has none: GCC's own (gnu17) fuses a float
# multiply and add into one instruction, across statements too, where
# -std=c11 doesn't, so the bench's float code is the cart's.
cc="arm-none-eabi-gcc -mcpu=cortex-m33 -mthumb -march=armv8-m.main+fp+dsp -mfloat-abi=softfp -ffunction-sections"
objs=
if [ -n "$hot" ]; then
    o=$(mktemp -d "${TMPDIR:-/tmp}/armcount-hot.XXXXXX")
    trap 'rm -rf "$o"' EXIT
    n=0
    for f in $hot; do
        n=$((n + 1))
        # shellcheck disable=SC2086
        $cc -O2 -fdata-sections -I"$sdk" -I"$kit/lib" -I"$here" "$@" -I"$here/include" -O3 -fno-data-sections -c "$f" -o "$o/hot$n.o"
        objs="$objs $o/hot$n.o"
    done
fi
# shellcheck disable=SC2086
$cc -O2 -fdata-sections -I"$sdk" -I"$kit/lib" -I"$here" "$@" -I"$here/include" \
    $files $objs -nostartfiles -T "$here/bench.ld" --specs=nosys.specs -Wl,--gc-sections -lm -o "$out"
