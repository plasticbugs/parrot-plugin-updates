#!/bin/sh
# mame-dump.sh DESC OUTDIR [options] -- MAME's side of a compare: the system
# the description names, run headless with dump.lua, writing OUTDIR/mame.dump
# (and mame.pix, mame.rot, mame.taps, mame.log). README.md has the formats.
#
#   -roms ZIP      the set's zip, copied into a fresh rompath as SYSTEM.zip.
#                  Again for a parent or a device's zip, copied under its own
#                  name. (MC_ROMS stands in for the first.)
#   -frames N      frames to write (default: the description's, else 600)
#   -script FILE   the input script ("frame name hex" lines)
#   -pixevery N    every Nth frame's picture (default: the description's)
#   -wav FILE      MAME's sound to FILE too (-wavwrite works with -sound none)
#   -debug         MAME's debugger on, headless (-debug -debugger none), for a
#                  trace (mame-trace.sh); dump.lua skips the frame_done it
#                  calls at time 0
#   -seconds N     the time limit (default: frames / fps + 30)
#   -cfg FILE      MAME's cfg file for the system (its DIP switches, as
#                  MAME keeps a change made in its menu), into the run's cfg
#                  folder: <port tag=":DSWA" type="DIPSWITCH" mask="192"
#                  defvalue="128" value="192" />. type is DIPSWITCH for a
#                  <dipswitch> of mame -listxml and CONFIG for a
#                  <configuration> (Pac-Man's Difficulty and Ghost Names):
#                  MAME ignores a line of the wrong type without a word
#   -media OPT VALUE
#                  MAME's -OPT VALUE: a media or slot option of the system, as
#                  -media cart game.col or -media exp sgm (a ColecoVision with
#                  the Super Game Module). VALUE is made a full path when it is
#                  a file. Again for more. Options that would change how MAME
#                  runs (the display, sound, time, paths, debugger, recording)
#                  are refused, and the headless flags come after these.
#
# MAME always runs headless: SDL's dummy video driver, no video, no window
# that could take the screen, no sound, no throttle, and -seconds_to_run so
# it can't hang. Its config, NVRAM and snapshots go to the temporary
# rompath, and -noreadconfig keeps any mame.ini out, so every run starts the
# same. Exit status 1 if MAME didn't write every frame.
set -e
here=$(cd "$(dirname "$0")" && pwd)
die() { echo "mame-dump.sh: $*" >&2; exit 2; }
[ $# -ge 2 ] || die "usage: mame-dump.sh DESC OUTDIR [-roms ZIP]... [-frames N] [-script FILE] [-pixevery N] [-wav FILE] [-debug] [-seconds N] [-media OPT VALUE]... [-cfg FILE]"
desc=$1; out=$2; shift 2
[ -f "$desc" ] || die "no description $desc"
abs() { (cd "$(dirname "$1")" && echo "$(pwd)/$(basename "$1")"); }
nl='
'
# a media or slot option: its name checked, its value a full path if it's a file
media_opt() {
    o=${1#-}
    case $o in
    ''|*[!a-z0-9_:.]*) die "-media $1: not a MAME option name" ;;
    esac
    case ${o#no} in
    window*|maximize*|full*|video*|sound*|audio*|samplerate*|seconds_to_run|str|throttle*|frameskip|fs|speed|\
    refreshspeed|rompath|rp|*path|*_directory|autoboot*|debug*|wavwrite|aviwrite|mngwrite|snapname|readconfig|\
    skip_gameinfo|keepaspect|switchres|resolution*|screen*|view*|console|plugin*|script|record|playback|state|autosave|\
    sdl*|gl*|bgfx*|ui*|*config*|*provider|language)
        die "-media $1: that would change how MAME runs (headless, timed, in its own folders), not what it runs" ;;
    esac
    v=$2
    case $v in *"$nl"*) die "-media $1: a value with a new line" ;; esac
    [ ! -f "$v" ] || v=$(abs "$v")
    media="${media:+$media$nl}-$o$nl$v"
}
roms=; frames=; script=; pixevery=; wav=; debug=; secs=; cfg=; media=
while [ $# -gt 0 ]; do
    case $1 in
    -roms) [ $# -ge 2 ] || die "-roms needs a zip"; roms="$roms
$2"; shift 2 ;;
    -frames) frames=$2; shift 2 ;;
    -script) script=$2; shift 2 ;;
    -pixevery) pixevery=$2; shift 2 ;;
    -wav) wav=$2; shift 2 ;;
    -debug) debug=1; shift ;;
    -seconds) secs=$2; shift 2 ;;
    -cfg) cfg=$2; shift 2 ;;
    -media) [ $# -ge 3 ] || die "-media OPT VALUE"; media_opt "$2" "$3"; shift 3 ;;
    *) die "what is $1?" ;;
    esac
done
[ -n "$roms" ] || roms="
${MC_ROMS:?-roms ZIP or MC_ROMS: the set zip}"
# the description's system, frames, pixevery and fps (the first of each)
field() { sed -n "s/#.*//; s/^[[:space:]]*$1[[:space:]][[:space:]]*\([^[:space:]]*\).*/\1/p" "$desc" | head -n 1; }
system=$(field system)
[ -n "$system" ] || die "$desc names no system"
[ -n "$frames" ] || frames=$(field frames)
[ -n "$frames" ] || frames=600
[ -n "$pixevery" ] || pixevery=$(field pixevery)
[ -n "$pixevery" ] || pixevery=0
fps=$(field fps)
[ -n "$fps" ] || fps=60
[ -n "$secs" ] || secs=$(awk -v f="$frames" -v r="$fps" 'BEGIN { printf "%d", f / r + 30.999 }')
[ -z "$script" ] || [ -f "$script" ] || die "no script $script"
[ -z "$cfg" ] || [ -f "$cfg" ] || die "no cfg $cfg"

mkdir -p "$out"
out=$(cd "$out" && pwd)
desc=$(cd "$(dirname "$desc")" && pwd)/$(basename "$desc")
[ -z "$script" ] || script=$(cd "$(dirname "$script")" && pwd)/$(basename "$script")
rm -f "$out/mame.dump" "$out/mame.pix" "$out/mame.rot" "$out/mame.taps" "$out/mame.done"

rp=$(mktemp -d "${TMPDIR:-/tmp}/mame-compare.XXXXXX")
trap 'rm -rf "$rp"' EXIT
first=1
printf '%s\n' "$roms" | while IFS= read -r z; do
    [ -n "$z" ] || continue
    [ -f "$z" ] || { echo "mame-dump.sh: no zip $z" >&2; exit 2; }
    if [ $first = 1 ]; then cp "$z" "$rp/$system.zip"; first=0; else cp "$z" "$rp/"; fi
done
mkdir "$rp/cfg" "$rp/nvram" "$rp/snap"
[ -z "$cfg" ] || cp "$cfg" "$rp/cfg/$system.cfg"

# the -media options, as arguments (before the headless flags, so those win)
set --
if [ -n "$media" ]; then
    while IFS= read -r a; do set -- "$@" "$a"; done <<EOF
$media
EOF
fi
status=0
MC_DESC="$desc" MC_OUT="$out" MC_FRAMES="$frames" MC_SCRIPT="$script" MC_PIXEVERY="$pixevery" \
SDL_VIDEODRIVER=dummy mame "$system" "$@" -noreadconfig -rompath "$rp" ${debug:+-debug -debugger none} \
    -video none -videodriver dummy -window -nomaximize -sound none \
    -nothrottle -frameskip 0 -skip_gameinfo -seconds_to_run "$secs" \
    -cfg_directory "$rp/cfg" -nvram_directory "$rp/nvram" -snapshot_directory "$rp/snap" \
    -autoboot_delay 0 -autoboot_script "$here/dump.lua" ${wav:+-wavwrite "$wav"} >"$out/mame.log" 2>&1 || status=$?
if [ ! -f "$out/mame.done" ]; then
    echo "mame-dump.sh: MAME stopped before frame $frames (status $status); the end of $out/mame.log:" >&2
    tail -n 20 "$out/mame.log" >&2
    exit 1
fi
cat "$out/mame.done"
