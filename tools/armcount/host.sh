#!/bin/sh
# tools/armcount/host.sh OUT BENCH.c [MORE.c ...] [--hot HOT.c ...] [-- CFLAGS ...]
#
# The same bench as tools/armcount/build.sh, built for this computer with
# its own compiler (cc, or CC) and BENCH_HOST defined, to print each list's
# own numbers as fast as the computer goes (tools/armcount/bench.c's
# bench_mark). The files and options are build.sh's. Functions the bench
# never calls are left out at the link, on the Mac (-dead_strip) and on
# Linux (--gc-sections) alike, so a file with a function that wants the
# card (lib/arcade's arc_roms_load) links without the card's code.
#
#   tools/armcount/host.sh /tmp/bench tools/armcount/bench.c sdk/firmware/revc/sdk/cvscale.c
#   BENCH_LISTS=120 /tmp/bench
#
# armcount.py's --load bench_data=FILE is BENCH_DATA=FILE here, through
# benchclock.h's bench_load() (bench.c calls it). cvpsram.h is
# tools/armcount/host/cvpsram.h here, 8 MB of this computer's memory.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../.." && pwd)
sdk=$kit/sdk/firmware/revc/sdk
out=${1:?usage: tools/armcount/host.sh OUT BENCH.c [MORE.c ...] [--hot HOT.c ...] [-- CFLAGS ...]}
shift
files= hot=
while [ $# -gt 0 ] && [ "$1" != -- ] && [ "$1" != --hot ]; do files="$files $1"; shift; done
if [ "$1" = --hot ]; then
    shift
    while [ $# -gt 0 ] && [ "$1" != -- ]; do hot="$hot $1"; shift; done
fi
[ "$1" = -- ] && shift
[ -n "$files" ] || { echo "host.sh: which bench? (tools/armcount/bench.c is one)" >&2; exit 2; }
case $(uname -s) in
    Darwin) strip_unused=-Wl,-dead_strip ;;
    *) strip_unused=-Wl,--gc-sections ;;
esac
cc="${CC:-cc} -std=gnu11 -DBENCH_HOST -ffunction-sections -fdata-sections"
o=$(mktemp -d "${TMPDIR:-/tmp}/armcount-host.XXXXXX")
trap 'rm -rf "$o"' EXIT
objs= n=0
for f in $files $hot; do
    n=$((n + 1))
    case " $hot " in *" $f "*) opt=-O3 ;; *) opt=-O2 ;; esac
    # shellcheck disable=SC2086
    $cc -O2 -I"$here/host" -I"$sdk" -I"$kit/lib" -I"$here" "$@" $opt -c "$f" -o "$o/f$n.o"
    objs="$objs $o/f$n.o"
done
# shellcheck disable=SC2086
$cc $objs $strip_unused -lm -o "$out"
