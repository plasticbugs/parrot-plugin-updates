#!/bin/sh
# sim/test.sh [NAME...] -- the simulator, checked headless: the kit's
# examples and the template's plugin, each built with sim/run.sh and run
# with --headless and a script of inputs, as test/run.sh runs them on the
# models alone. No window opens and nothing plays.
#
# For each: the log must say what test/run.sh's does; the picture must be a
# 256x192 screenshot; and where test/run.sh has run first (its pictures in
# $TMPDIR/parrotcart-test), the simulator's picture and log must be the
# same as its. Beyond that, what only the simulator does: the Sound
# example's scale, in tune in the WAV; the SD card as a folder, the save
# landing in it as a file; a file opened with --open.
#
#   sim/test.sh                 everything
#   sim/test.sh sound sd-card   just those
#
# The names: hello screen sound usb-gamepad usb-keyboard-mouse usb-midi-out
# sd-card open-file frames samples two-controllers psram lua clash-ok vdp
# usb midi-timed font timers leave vendor. Pictures and logs: build-sim/test/.
set -e
# (on Windows, in Git Bash or MSYS2: C:/... paths throughout, and the shell
# told not to turn the card's "/NOTES/..." into a path on this computer)
kit=$(cd "$(dirname "$0")/.." && { pwd -W 2>/dev/null || pwd; })
export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
out=$kit/build-sim/test
host=${TMPDIR:-/tmp}/parrotcart-test
mkdir -p "$out"
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy  # (the simulator insists, headless, anyway)
py=
for p in python3 python; do "$p" -c 'import sys' >/dev/null 2>&1 && { py=$p; break; }; done
[ -n "$py" ] || { echo "sim/test.sh: needs Python 3"; exit 2; }
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) windows=1 ;; *) windows=0 ;; esac
status=0
ONLY="$*"
wanted() { [ -z "$ONLY" ] && return 0; case " $ONLY " in *" $1 "*) return 0 ;; esac; return 1; }
fail() { echo "  FAIL: $*"; status=1; }
compared=0

# run NAME DIR [simulator options] -- the plugin in DIR, headless; o= its
# output, $out/NAME. A run clears that folder only if a run made it (it holds
# .sim-test, or run.txt from an older sim/test.sh), so a card folder with the
# test's name is left alone and the test fails. CLASH_OK=1 allows one
# failure, as test/run.sh's PC_CLASH_OK: three colours in an 8-pixel run,
# for a game drawn in lines that cross. Every other failure still counts.
run() {
    run_sim "$@"
    CLASH_OK=
}
run_sim() {
    name=$1; dir=$2; shift 2
    o=$out/$name
    echo "$name"
    skip=
    if [ -e "$o" ] && [ ! -f "$o/.sim-test" ] && [ ! -f "$o/run.txt" ] && [ -n "$(ls -A "$o" 2>/dev/null)" ]; then
        fail "$o isn't a test's output, so it stays: give the test or that folder another name"
        skip=1; return 0
    fi
    rm -rf "$o"; mkdir -p "$o"; : > "$o/.sim-test"
    [ -d "$dir" ] || { echo "  (not here: $dir)"; skip=1; return 0; }
    code=0
    "$kit/sim/run.sh" "$dir" --headless --out "$o" "$@" >"$o/run.txt" 2>&1 || code=$?
    if [ $code != 0 ] && [ -n "${CLASH_OK:-}" ] && "$kit/test/clash-only.sh" "$o/run.txt" $code; then
        code=0
        sed -i.bak 's/ -- FAILED$//' "$o/run.txt"; rm -f "$o/run.txt.bak"
        echo "  (CLASH_OK: colour clash allowed, $(grep -c 'colour clash\|three colours' "$o/run.txt") lines about it in $o/run.txt)"
    fi
    if [ $code != 0 ]; then
        fail "the simulator stopped with an error:"; grep -v 'colour clash' "$o/run.txt" | sed 's/^/    /' | tail -15
    fi
    # (warnings fail the check, as in test/run.sh; not MSVC's, about code written for GCC)
    if grep -q 'compiler warnings' "$o/run.txt"; then
        if [ $windows = 1 ]; then grep 'compiler warnings' "$o/run.txt"; else fail "$(grep 'compiler warnings' "$o/run.txt")"; fi
    fi
    grep '^  [0-9]* ms' "$o/run.txt" || true
    [ -f "$o/screen.png" ] && { "$py" -I "$kit/tools/png256.py" check "$o/screen.png" >/dev/null || fail "screen.png isn't a 256x192 screenshot"; }
    same_as "$name"
}

# midi_log FILE LINE... -- what --midi-log wrote: these lines, no others
midi_log() {
    [ -z "$skip" ] || return 0
    f=$1; shift
    printf '%s\n' "$@" > "$f.want"
    cmp -s "$f" "$f.want" || { fail "$f isn't what the plugin should have sent:"; diff "$f.want" "$f" | head -8 | sed 's/^/    /'; }
}

# same_as NAME [picture] -- the last run's picture and log against test/run.sh's
# NAME, if it has run (the picture only: a card folder isn't macOS's image, so
# its sector reads, and the log's times, differ)
same_as() {
    [ -z "$skip" ] && [ -f "$host/$1/screen.png" ] || return 0
    compared=$((compared + 1))
    if "$py" -I "$kit/tools/png256.py" same "$o/screen.png" "$host/$1/screen.png" >"$o/same.txt" 2>&1; then
        echo "  test/host: the same picture"
    else fail "the picture isn't test/host's $1: $(cat "$o/same.txt")"; fi
    if [ "$2" != picture ] && [ -f "$host/$1/log.txt" ] && ! cmp -s "$o/log.txt" "$host/$1/log.txt"; then
        fail "the log isn't test/host's $1:"; diff "$host/$1/log.txt" "$o/log.txt" | head -8 | sed 's/^/    /'
    fi
}

# expect PATTERN... -- in the last run's log (grep -E); one that starts
# with ! must not be in it
expect() {
    [ -z "$skip" ] || return 0
    for want in "$@"; do
        case $want in
        !*) ! grep -Eq -- "${want#!}" "$o/log.txt" || fail "$o/log.txt has: ${want#!}" ;;
        *) grep -Eq -- "$want" "$o/log.txt" || fail "nothing in $o/log.txt matches: $want" ;;
        esac
    done
}

# save_check FILE MAGIC RUNS -- a save file a plugin wrote in a card folder:
# 512 bytes, starting with MAGIC, a run count at byte 8 (as test/run.sh's
# card_check reads it on a card image)
save_check() {
    got=$("$py" -I -c 'import struct,sys; d=open(sys.argv[1],"rb").read(); print(len(d), d[:len(sys.argv[2])].decode(), struct.unpack_from("<I", d, 8)[0])' "$1" "$2" 2>&1) || true
    if [ "$got" = "512 $2 $3" ]; then echo "  the folder: $(basename "$1") is 512 bytes, run $3"
    else fail "$1: $got (wanted run $3)"; fi
}

# lua_save_check FILE [TEXT] -- a save a Lua script wrote with file.save()
# in a card folder (tools/lua-save.py reads it), holding TEXT if given;
# lua_no_file FILE -- no such file
lua_save_check() {
    [ -z "$skip" ] || return 0
    if got=$("$py" -I "$kit/tools/lua-save.py" "$1" ${2+"$2"}); then echo "  the folder: $(basename "$1") is $got"
    else fail "$1: $got"; fi
}
lua_no_file() {
    [ -z "$skip" ] || return 0
    if [ -e "$1" ]; then fail "$1 is there"; else echo "  the folder: no $(basename "$1")"; fi
}

# a card, as a folder: test/run.sh's tree
tree() {
    rm -rf "$1"
    mkdir -p "$1/NOTES" "$1/PLUGINS"
    printf 'Hello from the card.\nThis is the first file.\n' > "$1/A first file.txt"
    i=1; : > "$1/NOTES/Long story.txt"
    while [ $i -le 60 ]; do echo "Line $i of a story long enough to scroll, and to wrap around the screen's 30 columns." >> "$1/NOTES/Long story.txt"; i=$((i + 1)); done
}

# ---- the plugin in src/ (tools/new-plugin.py rewrites this part) ----
# Each run fails on any rule the models see (test/host/host.c). With expect,
# add what your plugin's log must show, as grep -E patterns:
# its note ('note "Saved"'), PSG bytes ('psg 9F'), MIDI ('midi 90 3C'). A
# pattern that starts with ! must not show ('!psg.* F0').
# Updates without the network, as test/run.sh's runs of the same names
if wanted updates; then
    run updates-nocard "$kit/src" --ms 2000
    expect 'RESET: back to the menu, its bottom line "Online Updater"'
    tree "$out/card"
    "$py" -I "$kit/test/cvp.py" "$out/card/PLUGINS/TINY.CVP" test.tiny Tiny 0.1.0 9000
    mkdir -p "$out/card/PLUGINS/ARCADE"
    run updates "$kit/src" --card "$out/card" --ms 3000
    expect 'RESET: back to the menu, its bottom line "Online Updater"'
fi
if wanted updates-finish; then
    # an update the power cut halfway: the next start finishes it
    tree "$out/card"
    "$py" -I "$kit/test/cvp.py" "$out/card/PLUGINS/TINY.CVP" test.tiny Tiny 0.1.0 9000
    "$py" -I "$kit/test/cvp.py" "$out/card/PLUGINS/TINY.CVP.PART" test.tiny Tiny 0.1.1 12000 "$out/card/PLUGINS/TINY.CVP.OK" TINY.CVP
    cp "$out/card/PLUGINS/TINY.CVP.PART" "$out/tiny-new.cvp"
    run updates-finish "$kit/src" --card "$out/card" --ms 4000
    expect 'RESET: back to the menu, its bottom line "Online Updater"'
    if [ -z "$skip" ]; then
        if cmp -s "$out/card/PLUGINS/TINY.CVP" "$out/tiny-new.cvp" && ! ls "$out/card/PLUGINS" | grep -q 'PART\|\.OK\|-NEW'; then
            echo "  the folder: the update was finished, and nothing is left over"
        else fail "the update wasn't finished: $(ls "$out/card/PLUGINS" | tr '\n' ' ')"; fi
    fi
fi
# ---- the examples ----
# (left out with examples/: tools/new-plugin.py --examples keeps them)

[ $compared = 0 ] && echo "(no test/host pictures to compare with: test/run.sh hasn't run here)"
[ $status = 0 ] && echo "all simulator checks passed (pictures: $out/*/screen.png)"
exit $status
