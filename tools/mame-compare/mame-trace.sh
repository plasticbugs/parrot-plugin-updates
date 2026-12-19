#!/bin/sh
# mame-trace.sh DESC OUTDIR [options] -- MAME's debugger traces of the CPUs,
# an instruction a line with the registers, for frames FROM+1 to N of the
# run mame-dump.sh would make (the same input script and frames), and MAME's
# disassembly of what's asked. README.md "Traces" has the files.
#
#   -roms ZIP          as mame-dump.sh (again for a parent or a device's zip)
#   -from F            start the traces at frame F's end (default 0: power on)
#   -frames N          the last frame traced (default F + 10)
#   -cpu TAG[=REG:SIZE,...]
#                      a CPU to trace, with these registers (MAME's state
#                      names, SIZE 1, 2 or 4 bytes). Again for more. Default:
#                      each regs line of DESC, with its registers but the PC
#                      (each line already has it); "-cpu none" for no trace
#   -dasm TAG FIRST LAST
#                      MAME's dasm of FIRST..LAST on that CPU at frame F's
#                      end (a banked area as it is mapped then). Again for more
#   -script FILE       the input script, as mame-dump.sh
#   -loops             let MAME fold loops ("loops for N instructions")
#   -seconds N         mame-dump.sh's time limit
#   -media OPT VALUE   a media or slot option, as mame-dump.sh (-media cart
#                      game.col, -media exp sgm). Again for more
#
# OUTDIR gets trace-TAG.txt for each CPU, dasm-TAG-FIRST-LAST.txt for each
# dasm, and the run's mame.dump, mame.taps and mame.done.
#
# The debugger writes registers only for the CPU it shows, so each CPU with
# registers gets a run of its own (the others are traced in the first). MAME
# runs the same each time; the runs' dumps must be the same bytes, or the
# traces aren't of one run and this fails. MAME runs headless, with
# -debug -debugger none (mame-dump.sh -debug).
set -e
here=$(cd "$(dirname "$0")" && pwd)
die() { echo "mame-trace.sh: $*" >&2; exit 2; }
[ $# -ge 2 ] || die "usage: mame-trace.sh DESC OUTDIR [-roms ZIP]... [-from F] [-frames N] [-cpu TAG[=REG:SIZE,...]]... [-dasm TAG FIRST LAST]... [-script FILE] [-loops] [-seconds N] [-media OPT VALUE]..."
desc=$1; out=$2; shift 2
[ -f "$desc" ] || die "no description $desc"
abs() { (cd "$(dirname "$1")" && echo "$(pwd)/$(basename "$1")"); }
desc=$(abs "$desc")
nl='
'
roms=; from=0; frames=; cpus=; nocpu=; dasm=; script=; loops=; secs=; media=
while [ $# -gt 0 ]; do
    case $1 in
    -roms) [ $# -ge 2 ] && [ -f "$2" ] || die "-roms needs a zip"; roms="$roms -roms $(abs "$2")"; shift 2 ;;
    -from) from=$2; shift 2 ;;
    -frames) frames=$2; shift 2 ;;
    -cpu) [ $# -ge 2 ] || die "-cpu needs a tag"
        if [ "$2" = none ]; then nocpu=1; else cpus="$cpus $2"; fi; shift 2 ;;
    -dasm) [ $# -ge 4 ] || die "-dasm TAG FIRST LAST"; dasm="$dasm $2,$3,$4"; shift 4 ;;
    -script) [ -f "$2" ] || die "no script $2"; script=$(abs "$2"); shift 2 ;;
    -loops) loops=1; shift ;;
    -seconds) secs=$2; shift 2 ;;
    -media) [ $# -ge 3 ] || die "-media OPT VALUE"
        case $2$3 in *"$nl"*) die "-media: a new line" ;; esac
        v=$3; [ ! -f "$v" ] || v=$(abs "$v")      # (MAME runs in another folder)
        media="${media:+$media$nl}-media$nl$2$nl$v"; shift 3 ;;
    *) die "what is $1?" ;;
    esac
done
case $from in ''|*[!0-9]*) die "-from is a frame" ;; esac
[ -n "$frames" ] || frames=$((from + 10))
case $frames in ''|*[!0-9]*) die "-frames is a frame" ;; esac
[ "$frames" -gt "$from" ] || die "-frames $frames is not after -from $from"
# (roms can't have spaces: they go through $roms unquoted)
case $roms in *"  "*) die "a zip's path has two spaces running" ;; esac

# the CPUs: -cpu, else the description's regs lines without their PC
if [ -z "$cpus" ] && [ -z "$nocpu" ]; then
    cpus=$(sed -n 's/#.*//; s/^[[:space:]]*regs[[:space:]][[:space:]]*\("[^"]*"[[:space:]]*\)\{0,1\}//p' "$desc" |
        awk '{ r = ""; for (i = 2; i <= NF; i++) { split($i, p, ":"); if (toupper(p[1]) != "PC") r = r (r == "" ? "" : ",") $i }
               printf " %s%s", $1, (r == "" ? "" : "=" r) }')
fi
[ -n "$cpus$dasm" ] || die "nothing to trace: no -cpu, no -dasm, and no regs line in $desc"

# the runs: one for each CPU with registers, the others in the first
plain=; withregs=
for c in $cpus; do
    case $c in *=*) withregs="$withregs $c" ;; *) plain="$plain $c" ;; esac
done
runs=
if [ -z "$withregs" ]; then runs="plain"; else
    k=0; for c in $withregs; do k=$((k + 1)); runs="$runs $k"; done
fi

mkdir -p "$out"
out=$(cd "$out" && pwd)
rm -f "$out"/trace-*.txt "$out"/dasm-*.txt "$out/mame.dump" "$out/mame.taps" "$out/mame.done"
first=
status=0
for r in $runs; do
    if [ "$r" = plain ]; then these=$plain; else
        these=$(echo $withregs | awk -v k="$r" '{ print $k }')
        [ -n "$first" ] || these="$these$plain"
    fi
    run=$out/.run-$r
    rm -rf "$run"; mkdir -p "$run/dump"
    echo "== mame-trace.sh: frames $((from + 1)) to $frames:$(echo " $these" | sed 's/=[^ ]*//g; s/^ *$/ no trace, dasm only/')" >&2
    # (MAME runs in the run's folder: the debugger writes its files there)
    # shellcheck disable=SC2086
    (cd "$run" && set -- && if [ -n "$media" ]; then while IFS= read -r a; do set -- "$@" "$a"; done <<EOF
$media
EOF
    fi &&
    MC_TRACE="$here/trace.lua" MC_TRACE_CPUS="$these" MC_TRACE_FROM="$from" \
        MC_TRACE_DASM="$([ -z "$first" ] && echo "$dasm")" MC_TRACE_LOOPS="$loops" \
        "$here/mame-dump.sh" "$desc" "$run/dump" $roms -frames "$frames" -pixevery 0 -debug \
        ${script:+-script "$script"} ${secs:+-seconds "$secs"} "$@" > /dev/null) || { status=1; break; }
    if [ -z "$first" ]; then
        first=$run
        for x in dump taps done; do [ ! -f "$run/dump/mame.$x" ] || cp "$run/dump/mame.$x" "$out/"; done
    elif ! cmp -s "$first/dump/mame.dump" "$run/dump/mame.dump"; then
        echo "mame-trace.sh: run $r dumped other bytes than the first: MAME didn't run the same, the traces aren't of one run" >&2
        status=1
    fi
    for f in "$run"/trace-*.txt "$run"/dasm-*.txt; do [ ! -f "$f" ] || mv "$f" "$out/"; done
done
for r in $runs; do rm -rf "$out/.run-$r"; done
[ $status = 0 ] || exit 1
for f in "$out"/trace-*.txt "$out"/dasm-*.txt; do
    [ ! -f "$f" ] || echo "$(basename "$f"): $(wc -l < "$f" | tr -d ' ') lines"
done
