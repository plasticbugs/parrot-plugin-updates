#!/bin/sh
# test/host/build.sh PLUGIN_DIR OUT_BINARY [options] -- a plugin's own sources
# built for the Mac against test/host/host.c (which see). Every .c, .cpp and
# .cc in PLUGIN_DIR is compiled as it is (C11, C++17), its main() renamed
# (a C++ main is handed on as C by sim/cxxmain.cpp), except files that
# talk to TinyUSB (#include "tusb.h"): host.c answers for those. The USB
# features its cvcart_features() turns on (in PLUGIN_DIR/CMakeLists.txt, or
# the one above it for src/) are the CVUSB_* switches of everything built
# here: test/host/plugin.cmake reads them (so needs CMake), for the
# simulator too, with the defines that change what a plugin does
# (plugin.cmake's PLUGIN_SHARED_DEFINES: lib/dips's DIPS_NO_CREATE) wherever
# the CMakeLists.txt gives them. The SDK's optional parts (swzip.c, which a plugin adds to
# its CMake sources, and cvfont.c and cvedit.c, which cvfont_use() and
# cvedit_use() add) are linked in when the plugin calls them.
#
# For a plugin that needs more to build, the simulator's options
# (sim/run.sh), each as many times as needed:
#   --src PATTERN     more .c files, relative to PLUGIN_DIR (--src '../lib/*.c')
#   --vendor PATTERN  someone else's .c files (an emulator's core): like
#                     --src, but built without UBSan and without warnings,
#                     as their own build would. ASan stays
#   --include DIR     another include folder, relative to PLUGIN_DIR (or, if
#                     it isn't there, to the current folder)
#   --define NAME[=V] a define
# A pattern is the shell's, with no spaces in it. test/run.sh's run passes
# these on (run NAME DIR [options] [patterns]).
set -e
kit=$(cd "$(dirname "$0")/../.." && pwd)
usage="usage: test/host/build.sh PLUGIN_DIR OUT_BINARY [--src P] [--vendor P] [--include DIR] [--define NAME]"
dir=$(cd "${1:?$usage}" && pwd)
out=${2:?$usage}
shift 2
sdk=$kit/sdk/firmware/revc
obj=$out.o.d
rm -rf "$obj"
mkdir -p "$obj"
nl='
'
# the files a pattern names, each a full path on a line of its own
files_of() {
    # shellcheck disable=SC2086
    case "$1" in /*) set -- $1 ;; *) set -- "$dir"/$1 ;; esac
    [ -e "$1" ] || { echo "test/host/build.sh: nothing is $1" >&2; return 1; }
    for f in "$@"; do printf '%s/%s\n' "$(cd "$(dirname "$f")" && pwd)" "$(basename "$f")"; done
}
srcs= vendor= extra=
while [ $# -gt 0 ]; do
    [ $# -gt 1 ] || { echo "test/host/build.sh: $1 needs a value" >&2; exit 2; }
    case "$1" in
        --src) srcs="$srcs$(files_of "$2")$nl" ;;
        --vendor) vendor="$vendor$(files_of "$2")$nl" ;;
        --include)
            case "$2" in /*) d=$2 ;; *) if [ -d "$dir/$2" ]; then d=$dir/$2; else d=$2; fi ;; esac
            [ -d "$d" ] || { echo "test/host/build.sh: --include $2: no such folder, in $dir or here" >&2; exit 2; }
            extra="$extra -I$(cd "$d" && pwd)" ;;
        --define) extra="$extra -D$2" ;;
        *) echo "test/host/build.sh: $1? (--src, --vendor, --include, --define)" >&2; exit 2 ;;
    esac
    shift 2
done

# the USB features, as -DCVUSB_PADS=1 ...: read by plugin.cmake, as the
# simulator reads them
features=$(cmake -DPLUGIN_DIR="$dir" -P "$kit/test/host/plugin.cmake")
# and the kit's lib/ files and include folders its CMakeLists.txt gives the
# plugin, as the device build has them (the simulator takes the same)
parts=$(cmake -DPLUGIN_DIR="$dir" -DPLUGIN_PARTS=1 -P "$kit/test/host/plugin.cmake")
for f in $(printf '%s\n' "$parts" | sed -n 's/^src //p'); do srcs="$srcs$(files_of "$f")$nl"; done
for d in $(printf '%s\n' "$parts" | sed -n 's/^inc //p'); do extra="$extra -I$d"; done
[ -z "$features" ] || features=" $features"
# (include/host_cvl.h first in every file: CVL_BLOCK is the models' launch
# block here, not the cart's address)
flags="-std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers
  -include $kit/test/host/include/host_cvl.h
  -I$kit/test/host/include -I$dir$extra -I$kit/lib -I$sdk/sdk -I$sdk/midihello$features"
# Unused functions are left out at the link, as on the cart (-Wl,--gc-sections
# there): an emulator core's calls that the plugin never makes need no stubs.
# On the Mac, an ELF section by name (__attribute__((section(".time_critical.x"))))
# isn't a Mach-O one, so it's a plain "used" there, as in the simulator.
# (The plugin's files only: build() below.)
plugin_flags=
case $(uname -s) in
    Darwin) strip_unused=-Wl,-dead_strip; plugin_flags="-Dsection(x)=used" ;;
    *) strip_unused=-Wl,--gc-sections; flags="$flags -ffunction-sections -fdata-sections" ;;
esac

# PLUGIN_DIR's .c files and --src's, then --vendor's, each once (a file of
# PLUGIN_DIR named by --vendor too is built as someone else's)
list=$( { for c in "$dir"/*.c "$dir"/*.cpp "$dir"/*.cc; do [ -e "$c" ] && printf '%s\n' "$c"; done; printf '%s' "$srcs"; } | awk 'NF && !seen[$0]++')
vendor=$(printf '%s' "$vendor" | awk 'NF && !seen[$0]++')
n=0
# GCC's warnings as well, the ones Linux's builds give (GitHub's runners
# build with GCC): with a GCC here that isn't the compiler already (HOST_GCC,
# else gcc-16 to gcc-11 or a gcc that is GCC, as Homebrew's gcc@13 is), each
# of the plugin's own files is compiled by it again, to assembly only, with
# the same flags. Its warnings fail the run, as cc's do. HOST_GCC=none: not
gcc_pass=
is_gcc() { "$1" --version 2>/dev/null | head -1 | grep -qv -i clang && "$1" -dM -E - </dev/null 2>/dev/null | grep -q '__GNUC__' && ! "$1" -dM -E - </dev/null 2>/dev/null | grep -q '__clang__'; }
if [ "$HOST_GCC" != none ] && ! is_gcc cc; then
    for g in ${HOST_GCC:-gcc-16 gcc-15 gcc-14 gcc-13 gcc-12 gcc-11 gcc}; do
        if command -v "$g" >/dev/null 2>&1 && is_gcc "$g"; then gcc_pass=$g; break; fi
    done
fi
# C++ the same, as C++17 (the simulator's), linked by c++ when there is any
cxx_flags=$(printf '%s\n' "$flags" | sed 's/-std=c11/-std=c++17/')
link=cc main_in_cxx=0
build() {       # build FILE [more flags]: one of the plugin's files
    c=$1; shift
    case "$c" in
        *.c) comp=cc f=$flags m=plugin_main ;;
        *.cpp|*.cc) comp=${CXX:-c++} f=$cxx_flags m=plugin_main_cxx link=${CXX:-c++}
            grep -q '^[[:space:]]*int[[:space:]][[:space:]]*main[[:space:]]*(' "$c" && main_in_cxx=1 ;;
        *) echo "test/host/build.sh: $c: a .c, .cpp or .cc file, please" >&2; exit 2 ;;
    esac
    n=$((n + 1))
    # shellcheck disable=SC2086
    $comp $f $plugin_flags "$@" -Dmain=$m -c "$c" -o "$obj/plugin$n.o"
    # shellcheck disable=SC2086
    [ -z "$gcc_pass" ] || [ "$1" = -w ] || "$gcc_pass" $f $plugin_flags "$@" -Dmain=$m -S "$c" -o "$obj/gcc$n.s"
}
IFS=$nl
for c in $list; do
    IFS=' 	'"$nl"
    if ! printf '%s\n' "$vendor" | grep -q -x -F -- "$c" && ! grep -q '#include "tusb.h"' "$c"; then build "$c"; fi
done
IFS=$nl
for c in $vendor; do
    IFS=' 	'"$nl"
    build "$c" -w -fno-sanitize=undefined
done
IFS=' 	'"$nl"
# shellcheck disable=SC2086
[ $main_in_cxx = 0 ] || $link $cxx_flags -c "$kit/sim/cxxmain.cpp" -o "$obj/cxxmain.o"
# shellcheck disable=SC2086
cc $flags -Dcvs_update=sdk_cvs_update -c "$sdk/sdk/cvscreen.c" -o "$obj/cvscreen.o"
# the SDK's parts a plugin adds to its sources when it uses them (swzip.c;
# cvfont.c and cvedit.c, by cvfont_use() and cvedit_use()), as a library:
# they fill in only what the plugin's own files don't have, so a plugin
# with its own copy still links
rm -f "$obj/libsdkextra.a"
for part in swzip cvfont cvedit; do
    # shellcheck disable=SC2086
    cc $flags -c "$sdk/sdk/$part.c" -o "$obj/$part.lib.o"
done
ar rcs "$obj/libsdkextra.a" "$obj"/*.lib.o
rm -f "$obj"/*.lib.o
# shellcheck disable=SC2086
cc $flags -c "$kit/test/host/host.c" -o "$obj/host.o.lib"
# shellcheck disable=SC2086
# (NET: the SDK's cvnet.c as it is, with its own SHA-256 in place of the
# RP2350's; the adapter's serial port is host.c's. PICO_UF2: cvpico.c as it
# is; the drives on the hub are host.c's)
for f in "$kit/test/host/tms9918.c" "$sdk/midihello/vdp.c" "$sdk/sdplayer/fsro.c" "$sdk/sdk/cvusb_keys.c" "$sdk/sdk/cvusb_midi.c" "$sdk/sdk/cvmidiq.c" "$sdk/sdk/cvscale.c" "$sdk/sdk/cvnet.c" "$sdk/sdk/cvpico.c"; do
    cc $flags -c "$f" -o "$obj/$(basename "$f" .c).o.lib"
done
# shellcheck disable=SC2086
$link -g -fsanitize=address,undefined "$obj"/*.o.lib "$obj"/*.o "$obj/libsdkextra.a" -lz -lm $strip_unused -o "$out"
