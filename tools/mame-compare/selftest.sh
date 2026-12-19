#!/bin/sh
# selftest.sh -- tools/mame-compare without MAME or ROMs (README.md "The self-test").
#
# 1. dump.lua runs in a fake MAME (selftest/fake_mame.lua, on the kit's own
#    Lua) and model.c writes the same made-up board with mame_compare.h: the
#    dumps, pictures and write logs must be the same bytes.
# 2. compare.py passes them, and catches each kind of difference model.c can
#    put in (or lets it pass, for a one-frame glitch and the registers).
# 3. The same with the video parts (selftest/video.desc): save-state items,
#    a palette, and an image rebuilt from a tap's writes; dump.lua on a MAME
#    without register_frame_done; and a check that the fake MAME, as MAME
#    does, drops the taps and notifiers a script doesn't keep.
# 4. pix2png.py turns the pictures into PNGs, and png256.py reads them:
#    turned by mame.rot (dump.lua's, from the screen's orientation) or a
#    model's .rot, or by --rot, and not at all for a .pix without one.
# 5. mame-dump.sh, with a stand-in `mame` that writes down how it was run,
#    passes every headless flag and a time limit, and copies the zip in;
#    -media passes a cartridge and a slot before them, and refuses options
#    that would change how MAME runs.
# 6. mame-trace.sh, with a stand-in `mame` that runs the fake MAME with a
#    fake debugger (as MAME 0.288's: tracelog writes for the CPU it shows),
#    writes each CPU's trace with its registers, a run each, and the dasm.
#
# Everything goes in a temporary folder. Exit status 1 on the first failure.
set -e
here=$(cd "$(dirname "$0")" && pwd)
kit=$(cd "$here/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/mame-compare-selftest.XXXXXX")
trap 'rm -rf "$work"' EXIT
st=$here/selftest
desc=$st/selftest.desc
fails=0
fail() { echo "FAIL: $*"; fails=$((fails + 1)); }
ok() { echo "ok: $*"; }

# ---- the two sides
cc -std=c11 -O1 -Wall -Wextra -Werror -I"$here" -o "$work/model" "$st/model.c"
mkdir "$work/lua"
for f in "$kit"/lua/vendor/lua-5.4.8/*.c; do
    cc -std=c11 -O1 -Wall -Wextra -Werror -c "$f" -o "$work/lua/$(basename "$f" .c).o"
done
cc -std=c11 -O1 -Wall -Wextra -Werror -I"$kit/lua/vendor/lua-5.4.8" -o "$work/lua_host" "$st/lua_host.c" "$work"/lua/*.o -lm

printf '3 in0 01\n5 in0 03\n7 :IN0 80\n9 in0 00\n' > "$work/script.txt"
run_mame() {    # run_mame OUTDIR DESC (FAKE_MODE from the environment)
    mkdir -p "$1"
    MC_DESC="$2" MC_OUT="$1" MC_SCRIPT="$work/script.txt" MC_FRAMES= MC_PIXEVERY= \
        "$work/lua_host" "$st/fake_mame.lua" "$here/dump.lua" > "$1/lua.log" 2>&1 || { cat "$1/lua.log"; return 1; }
}
run_mame "$work/a" "$desc" || fail "dump.lua in the fake MAME"
"$work/model" "$work/a" -script "$work/script.txt"
same=1
for x in dump pix taps; do
    cmp -s "$work/a/mame.$x" "$work/a/model.$x" || { fail "dump.lua's and mame_compare.h's .$x differ"; same=0; }
done
[ $same = 0 ] || ok "dump.lua (fake MAME) and mame_compare.h wrote the same dump, pictures and writes"
[ "$(cat "$work/a/mame.done")" = "frames 12" ] && ok "mame.done says 12 frames" || fail "mame.done: $(cat "$work/a/mame.done")"
n=$(wc -l < "$work/a/mame.taps" | tr -d ' ')
[ "$n" = 48 ] && ok "the tap logged its 48 writes and none outside it or after exit" || fail "the tap logged $n writes, not 48"

# frames numbered by machine time instead (frames_by_time): the same
{ cat "$desc"; echo "frames_by_time 1"; } > "$work/bytime.desc"
run_mame "$work/t" "$work/bytime.desc" || fail "dump.lua with frames_by_time"
cmp -s "$work/a/mame.dump" "$work/t/mame.dump" && ok "frames_by_time numbers the frames the same" || fail "frames_by_time"

# ---- compare.py: what passes and what fails (cdesc, the run ca and the
# model's options mextra: selftest.desc first, then the video parts)
cdesc=$desc; ca=$work/a; mextra=
cmpy() { python3 -I "$here/compare.py" "$cdesc" "$ca/mame.dump" "$work/b/model.dump" "$ca/mame.pix" "$work/b/model.pix" \
    --taps "$ca/mame.taps" "$work/b/model.taps" "$@"; }
expect() {      # expect STATUS WHAT TEXT MODEL-OPTIONS... [-- COMPARE-OPTIONS...]
    want=$1; what=$2; text=$3; shift 3
    mo=; co=; side=m
    for x in "$@"; do
        if [ "$x" = -- ]; then side=c; elif [ $side = m ]; then mo="$mo $x"; else co="$co $x"; fi
    done
    rm -rf "$work/b"; mkdir "$work/b"
    # shellcheck disable=SC2086
    "$work/model" "$work/b" -script "$work/script.txt" $mextra $mo
    # shellcheck disable=SC2086
    set +e; cmpy $co > "$work/out.txt" 2>&1; got=$?; set -e
    if [ $got != "$want" ]; then fail "$what: exit $got, want $want"; cat "$work/out.txt"; return; fi
    if [ -n "$text" ] && ! grep -qF "$text" "$work/out.txt"; then fail "$what: no \"$text\""; cat "$work/out.txt"; return; fi
    ok "$what (exit $got)"
}
expect 0 "the same run" "12/12 frames identical"
expect 0 "a one-frame glitch passes" "first difference frame 6 at 0040 (" -glitch 6
expect 1 "a difference two frames running fails" "first lasting difference frame 6 at 0040" -lasting 6
expect 1 "three bytes in a frame fail" "first lasting difference frame 5 at 0010" -burst 5
expect 0 "a register difference is shown" "first difference frame 4 at byte 1 (10 vs 11) [PC]" -reg 4
expect 1 "a register difference fails with --strict" "[PC]" -reg 4 -- --strict
expect 1 "a picture difference fails" "first difference 8 at 5,0" -pixel 8
expect 1 "a write's data fails" "write 7 differs" -tapdata 7
expect 1 "a write's time fails" "by 3.000 us" -taptime 9
expect 0 "a write's time within --slack-us passes" "by 3.000 us" -taptime 9 -- --slack-us 3
expect 0 "a write logged a frame later at the same time passes" "1 logged a frame apart (first: write 5" -tapframe 5
expect 1 "inputs applied before their frame fail (the pitfall)" "first lasting difference frame 3 at 0000" -early
expect 0 "--from skips the early frames" "frames compared: 6 (7..12)" -glitch 3 -- --from 7
expect 0 "--rebuild compares an image made from each log" "sound writes         12/12 frames identical" -- --rebuild sound 0x4000 0x4003
expect 1 "--rebuild shows a wrong write's data for the frame it lasts (the log fails it)" \
    "sound writes         11/12 frames identical, first difference frame 2 at 4002 (18 vs 19)" -tapdata 7 -- --rebuild sound 0x4000 0x4003

# ---- the video parts: save-state items, a palette, an image rebuilt from a tap
cat "$desc" "$st/video.desc" > "$work/video.desc"
run_mame "$work/v" "$work/video.desc" || fail "dump.lua with the video parts"
"$work/model" "$work/v" -script "$work/script.txt" -video
same=1
for x in dump pix taps; do
    cmp -s "$work/v/mame.$x" "$work/v/model.$x" || { fail "with the video parts, dump.lua's and mame_compare.h's .$x differ"; same=0; }
done
[ $same = 0 ] || ok "items, palettes and a rebuilt image: dump.lua (fake MAME) and mame_compare.h wrote the same bytes"
python3 -I - "$here" "$work/video.desc" "$work/v/mame.dump" "$work/v/mame.taps" <<'PY' && ok "the rebuilt part is compare.py's --rebuild of the same log, every frame" || fail "the rebuilt part and --rebuild differ"
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[1])
import compare
d = compare.parse_desc(sys.argv[2])
rec = 8 + sum(p['size'] for p in d['parts'])
dump = compare.frames(sys.argv[3], d['magic'].encode(), rec)
off = sum(p['size'] for p in d['parts'][:-1])          # (background is the last part)
img = compare.rebuild(compare.taps(sys.argv[4]), 'bg', 0xC000, 0xC03F, 0x55, max(dump))
sys.exit(0 if all(dump[f][off:off + 64] == img[f] for f in dump) else 1)
PY
FAKE_MODE=notifier run_mame "$work/n" "$work/video.desc" || fail "dump.lua without register_frame_done"
cmp -s "$work/v/mame.dump" "$work/n/mame.dump" && ok "without register_frame_done, dump.lua keeps a frame notifier: the same dump" ||
    fail "dump.lua with a frame notifier"
gc=$(FAKE_MODE=gc "$work/lua_host" "$st/fake_mame.lua" "$st/gc_check.lua" 2>&1)
[ "$gc" = "gc: kept tap 36, kept notifier 12, dropped tap 3, dropped notifier 1" ] &&
    ok "the fake MAME drops a tap and a notifier nothing keeps, as MAME does" || fail "the fake's collector: $gc"
cdesc=$work/video.desc; ca=$work/v; mextra=-video
expect 0 "the video parts, the same run" "background           12/12 frames identical"
expect 1 "a pen two frames running fails" "first lasting difference frame 5 at pen 2 (905007 vs 915007)" -pen 5
expect 0 "an item's entry in one frame passes" "first difference frame 6 at entry 2 (0DD6 vs 0CD6)" -entry 6
expect 1 "a wrong background write shows in the rebuilt image" "first lasting difference frame 3 at C027 (57 vs 47)" -bgdata 7
sed 's/item "words" : 0\/m_words 1 3 2/item "words" : 0\/m_words 1 3/' "$work/video.desc" > "$work/badsize.desc"
set +e; run_mame "$work/e" "$work/badsize.desc" > /dev/null; set -e
grep -qF 'm_words on : is 2 bytes an entry: item "words" : 0/m_words 1 3 2' "$work/e/lua.log" &&
    ok "an item of the wrong entry size says the line to write" || { fail "an item's size"; cat "$work/e/lua.log"; }
cdesc=$desc; ca=$work/a; mextra=

# ---- tapcheck.py: the log against the dumped registers
python3 -I "$here/tapcheck.py" "$desc" "$work/a/mame.dump" "$work/a/mame.taps" "sound regs" > "$work/tc.txt" &&
    grep -q "48 writes into sound regs (4 bytes of it), 11 frames checked, 0 came out wrong, 0 times went back" "$work/tc.txt" &&
    ok "tapcheck.py: the log gives the dumped registers" || { fail "tapcheck.py"; cat "$work/tc.txt"; }
rm -rf "$work/b"; mkdir "$work/b"
"$work/model" "$work/b" -script "$work/script.txt" -tapdata 7
set +e; python3 -I "$here/tapcheck.py" "$desc" "$work/a/mame.dump" "$work/b/model.taps" "sound regs" > "$work/tc.txt"; got=$?; set -e
[ $got = 1 ] && grep -q "first: frame 2 at 4002" "$work/tc.txt" && ok "tapcheck.py catches a wrong write (exit 1)" || { fail "tapcheck.py, a wrong write: exit $got"; cat "$work/tc.txt"; }

# ---- pix2png.py
python3 -I "$here/pix2png.py" "$work/a/mame.pix" "$work/png" --rot 90 --prefix m > /dev/null
n=$(ls "$work/png" | wc -l | tr -d ' ')
if [ "$n" = 3 ] && python3 -I -c "
import sys; sys.path.insert(0, '$kit/tools'); import png256
w, h, rows = png256.read('$work/png/m00004.png')
sys.exit(0 if (w, h) == (4, 6) and rows[5][3] == (9, 0, 4) else 1)   # (the raw 5,0 turned)"; then ok "pix2png.py: 3 pictures, turned to 4 by 6"; else fail "pix2png.py"; fi

# ---- png256.py on the .pix files: diff and zoom
rm -rf "$work/b"; mkdir "$work/b"
"$work/model" "$work/b" -script "$work/script.txt" -pixel 8
png() { python3 -I "$kit/tools/png256.py" "$@"; }
set +e; png diff "$work/a/mame.pix" "$work/b/model.pix" --out "$work/pd.png" > "$work/pd.txt"; got=$?; set -e
if [ $got = 1 ] && grep -q "^frame 8: 1 pixel differs, x 5-5, y 0-0" "$work/pd.txt" &&
   grep -q "^2 of 3 frames the same, the first difference at frame 8" "$work/pd.txt" && [ -s "$work/pd.png" ]; then
    ok "png256.py diff: frame 8's pixel at 5,0 (exit 1)"
else fail "png256.py diff of a wrong pixel: exit $got"; cat "$work/pd.txt"; fi
png diff "$work/a/mame.pix" "$work/a/model.pix" > /dev/null && ok "png256.py diff: the same pictures (exit 0)" || fail "png256.py diff of the same"
png diff "$work/a/mame.pix:4" "$work/png/m00004.png" > /dev/null && fail "png256.py diff: a turned picture taken as the same" || true
if png zoom "$work/a/mame.pix:4" "$work/z.png" 5 0 1 1 3 > /dev/null && python3 -I -c "
import sys; sys.path.insert(0, '$kit/tools'); import png256
w, h, rows = png256.read('$work/z.png')
sys.exit(0 if (w, h) == (3, 3) and {px for r in rows for px in r} == {(9, 0, 4)} else 1)"; then ok "png256.py zoom: frame 4's 5,0, 3 times the size"; else fail "png256.py zoom"; fi

# ---- the orientation: mame.rot, a model's .rot, --rot, and none
[ "$(cat "$work/a/mame.rot")" = "rot 0" ] && ok "dump.lua wrote the screen's orientation: rot 0" || fail "mame.rot: $(cat "$work/a/mame.rot")"
pngat() {   # pngat FILE.png W H X Y: is it W by H with the fake's (9, 0, 4) at X,Y
    python3 -I -c "
import sys; sys.path.insert(0, '$kit/tools'); import png256
w, h, rows = png256.read('$1')
sys.exit(0 if (w, h) == ($2, $3) and rows[$5][$4] == (9, 0, 4) else 1)"
}
FAKE_ROT=90 run_mame "$work/r" "$desc" || fail "dump.lua with a ROT90 screen"
[ "$(cat "$work/r/mame.rot")" = "rot 90" ] || fail "mame.rot for ROT90: $(cat "$work/r/mame.rot")"
python3 -I "$here/pix2png.py" "$work/r/mame.pix" "$work/pr" --prefix m > "$work/pr.txt"
grep -q "(turned as mame.rot says)" "$work/pr.txt" && pngat "$work/pr/m00004.png" 4 6 3 5 &&
    ok "pix2png.py turns a ROT90 game's pictures as mame.rot says, with no --rot" || fail "pix2png.py and mame.rot"
python3 -I "$here/pix2png.py" "$work/r/mame.pix" "$work/p0" --rot 0 --prefix m > /dev/null
pngat "$work/p0/m00004.png" 6 4 5 0 && ok "pix2png.py --rot 0: the bitmap as it is" || fail "pix2png.py --rot 0"
python3 -I "$here/pix2png.py" "$work/a/model.pix" "$work/pn" --prefix m > /dev/null
pngat "$work/pn/m00004.png" 6 4 5 0 && ok "pix2png.py: a .pix with no .rot isn't turned (as before)" || fail "pix2png.py without a .rot"
FAKE_ROT="90 flipx" run_mame "$work/rf" "$desc" || fail "dump.lua with a mirrored screen"
python3 -I "$here/pix2png.py" "$work/rf/mame.pix" "$work/pf" --prefix m > /dev/null
[ "$(cat "$work/rf/mame.rot")" = "rot 90 flipx" ] && pngat "$work/pf/m00004.png" 4 6 0 5 &&
    ok "rot 90 flipx: the axes swapped, nothing else" || fail "pix2png.py with rot 90 flipx"
rm -rf "$work/b"; mkdir "$work/b"
"$work/model" "$work/b" -script "$work/script.txt" -rot 90 -pixel 8
[ "$(cat "$work/b/model.rot")" = "rot 90" ] || fail "mc_pix_rot wrote $(cat "$work/b/model.rot")"
python3 -I "$here/pix2png.py" "$work/b/model.pix" "$work/pm" --prefix m > /dev/null
pngat "$work/pm/m00004.png" 4 6 3 5 && ok "a model's mc_pix_rot: pix2png.py turns its pictures too" || fail "pix2png.py and model.rot"
png side "$work/side.png" "$work/r/mame.pix:4" "$work/a/model.pix:4" > "$work/side.txt" &&
    grep -q "3 side by side (the third: where they differ)" "$work/side.txt" &&
    ok "png256.py side: a .pix with no .rot is turned as the other's mame.rot" || fail "png256.py side with one .rot: $(cat "$work/side.txt")"
set +e; png diff "$work/r/mame.pix" "$work/b/model.pix" > "$work/rd.txt"; got=$?; set -e
[ $got = 1 ] && grep -q "^frame 8: 1 pixel differs, x 3-3, y 5-5" "$work/rd.txt" &&
    ok "png256.py diff: the raw 5,0 is 3,5 turned" || { fail "png256.py diff, turned: exit $got"; cat "$work/rd.txt"; }
set +e; png diff "$work/r/mame.pix" "$work/b/model.pix" --rot 0 > "$work/rd.txt"; got=$?; set -e
[ $got = 1 ] && grep -q "^frame 8: 1 pixel differs, x 5-5, y 0-0" "$work/rd.txt" &&
    ok "png256.py diff --rot 0: in the bitmap's own x and y" || { fail "png256.py diff --rot 0: exit $got"; cat "$work/rd.txt"; }
png zoom "$work/r/mame.pix:4" "$work/rz.png" 3 5 1 1 2 > /dev/null && pngat "$work/rz.png" 2 2 1 1 &&
    ok "png256.py zoom: x and y in the turned picture" || fail "png256.py zoom, turned"

# ---- mame-dump.sh with a stand-in mame
mkdir -p "$work/bin" "$work/w"
cat > "$work/bin/mame" <<'EOF'
#!/bin/sh
{ echo "SDL_VIDEODRIVER=$SDL_VIDEODRIVER"; for a in "$@"; do echo "$a"; done; } > "$MC_OUT/args.txt"
while [ $# -gt 0 ]; do [ "$1" = -rompath ] && ls "$2" > "$MC_OUT/rompath.txt"; shift; done
[ -n "$FAKE_MAME_FAIL" ] || echo "frames $MC_FRAMES" > "$MC_OUT/mame.done"
EOF
chmod +x "$work/bin/mame"
echo zip > "$work/w/some-set.zip"
echo zip > "$work/w/parent.zip"
PATH="$work/bin:$PATH" "$here/mame-dump.sh" "$desc" "$work/w/out" -roms "$work/w/some-set.zip" -roms "$work/w/parent.zip" \
    -script "$work/script.txt" > /dev/null || fail "mame-dump.sh with the stand-in"
args=$work/w/out/args.txt
missing=
for flag in SDL_VIDEODRIVER=dummy fakeboard -noreadconfig -video none -videodriver dummy -window -nomaximize -sound none \
    -nothrottle -skip_gameinfo -seconds_to_run -autoboot_script -cfg_directory -nvram_directory; do
    grep -qxF -- "$flag" "$args" || missing="$missing $flag"
done
[ -z "$missing" ] && ok "mame-dump.sh runs MAME headless with a time limit" || fail "mame-dump.sh misses:$missing"
grep -qx -- -fullscreen "$args" && fail "mame-dump.sh passed -fullscreen"
secs=$(sed -n '/^-seconds_to_run$/{n;p;}' "$args")
[ "$secs" = 31 ] && ok "-seconds_to_run 31 for 12 frames at 60 a second" || fail "-seconds_to_run $secs"
[ "$(tr '\n' ' ' < "$work/w/out/rompath.txt")" = "cfg fakeboard.zip nvram parent.zip snap " ] &&
    ok "the rompath has the set as fakeboard.zip and the parent under its name" || fail "rompath: $(cat "$work/w/out/rompath.txt")"
set +e
FAKE_MAME_FAIL=1 PATH="$work/bin:$PATH" "$here/mame-dump.sh" "$desc" "$work/w/out2" -roms "$work/w/some-set.zip" > /dev/null 2>&1
got=$?
set -e
[ $got = 1 ] && ok "mame-dump.sh fails when MAME stops early" || fail "mame-dump.sh exit $got when MAME stopped early"
# -media: a cartridge (relative: made a full path) and a slot, before the headless flags, which stay
echo cart > "$work/w/game one.col"
cart=$(cd "$work/w" && pwd)/"game one.col"
(cd "$work/w" && PATH="$work/bin:$PATH" "$here/mame-dump.sh" "$desc" "$work/w/outm" -roms some-set.zip \
    -media cart "game one.col" -media -exp sgm -media ctrl2 "") > /dev/null || fail "mame-dump.sh -media"
args=$work/w/outm/args.txt
missing=
for flag in SDL_VIDEODRIVER=dummy -video none -videodriver dummy -window -nomaximize -sound -nothrottle -skip_gameinfo \
    -seconds_to_run; do
    grep -qxF -- "$flag" "$args" || missing="$missing $flag"
done
[ "$(sed -n 2,8p "$args" | tr '\n' '|')" = "fakeboard|-cart|$cart|-exp|sgm|-ctrl2||" ] && [ -z "$missing" ] &&
    [ "$(grep -n -x -- -video "$args" | cut -d: -f1)" -gt 8 ] && ! grep -qx -- -fullscreen "$args" &&
    ok "mame-dump.sh -media: -cart with a full path, -exp sgm, an empty slot, then the headless flags" ||
    fail "mame-dump.sh -media: missing$missing; $(tr '\n' ' ' < "$args")"
refused=
for o in fullscreen window nomaximize video videodriver sound seconds_to_run nothrottle rompath cfg_directory debug \
    autoboot_script wavwrite readconfig; do
    if PATH="$work/bin:$PATH" "$here/mame-dump.sh" "$desc" "$work/w/outx" -roms "$work/w/some-set.zip" -media "$o" 1 \
        > /dev/null 2>&1; then refused="$refused $o"; fi
done
[ -z "$refused" ] && ok "mame-dump.sh -media refuses options that would change how MAME runs (-fullscreen, -video, ...)" ||
    fail "mame-dump.sh -media let through:$refused"

# ---- mame-trace.sh with a stand-in mame that runs the fake, with its debugger
mkdir -p "$work/bin2"
cat > "$work/bin2/mame" <<'STANDIN'
#!/bin/sh
{ echo "run"; echo "SDL_VIDEODRIVER=$SDL_VIDEODRIVER"; for a in "$@"; do echo "$a"; done; } >> "$FAKE_ARGS_LOG"
debug=; for a in "$@"; do [ "$a" = -debug ] && debug=1; done
FAKE_DEBUG=$debug exec "$FAKE_LUA_HOST" "$FAKE_MAME" "$FAKE_DUMP_LUA"
STANDIN
chmod +x "$work/bin2/mame"
trace() {   # trace OUTDIR [mame-trace.sh's options]: FAKE_* from the environment
    o=$1; shift
    rm -f "$work/args.log"
    PATH="$work/bin2:$PATH" FAKE_ARGS_LOG="$work/args.log" FAKE_LUA_HOST="$work/lua_host" FAKE_MAME="$st/fake_mame.lua" \
        FAKE_DUMP_LUA="$here/dump.lua" "$here/mame-trace.sh" "$desc" "$o" -roms "$work/w/some-set.zip" "$@"
}
trace "$work/tr" -from 3 -frames 6 -dasm :audiocpu 0 0x3f -script "$work/script.txt" > "$work/tr.txt" 2>&1 || { fail "mame-trace.sh"; cat "$work/tr.txt"; }
printf -- '-- frame 3\nA=03 CC=53 1009: nop\n-- frame 4\nA=04 CC=54 100C: nop\n-- frame 5\nA=05 CC=55 100F: nop\n-- frame 6\n' > "$work/want-main.txt"
printf -- '-- frame 3\nSP=83FC 2003: nop\n-- frame 4\nSP=83FB 2004: nop\n-- frame 5\nSP=83FA 2005: nop\n-- frame 6\n' > "$work/want-snd.txt"
cmp -s "$work/tr/trace-maincpu.txt" "$work/want-main.txt" && cmp -s "$work/tr/trace-audiocpu.txt" "$work/want-snd.txt" &&
    ok "mame-trace.sh: frames 4 to 6, each CPU with its own registers (the regs lines' but PC), a frame mark at each end" ||
    { fail "mame-trace.sh's traces"; cat "$work/tr/trace-maincpu.txt" "$work/tr/trace-audiocpu.txt"; }
[ "$(cat "$work/tr/dasm-audiocpu-0000-003F.txt")" = "dasm of :audiocpu from 0x0, 0x40 bytes" ] &&
    ok "mame-trace.sh -dasm: the dasm names its CPU, in hex with 0x" || fail "the dasm: $(cat "$work/tr/dasm-audiocpu-0000-003F.txt")"
runs=$(grep -c '^run$' "$work/args.log")
missing=
for flag in -debug -debugger none SDL_VIDEODRIVER=dummy -video -videodriver dummy -window -nomaximize -sound -nothrottle \
    -skip_gameinfo -seconds_to_run -noreadconfig; do
    [ "$(grep -cxF -- "$flag" "$work/args.log")" -ge 2 ] || missing="$missing $flag"
done
[ "$runs" = 2 ] && [ -z "$missing" ] && ! grep -qx -- -fullscreen "$work/args.log" &&
    ok "mame-trace.sh: a run for each CPU with registers, each headless with -debug -debugger none" ||
    fail "mame-trace.sh's runs: $runs, missing:$missing"
mkdir -p "$work/t6"
MC_DESC="$desc" MC_OUT="$work/t6" MC_SCRIPT="$work/script.txt" MC_FRAMES=6 MC_PIXEVERY=0 \
    "$work/lua_host" "$st/fake_mame.lua" "$here/dump.lua" > /dev/null
cmp -s "$work/tr/mame.dump" "$work/t6/mame.dump" && ok "mame-trace.sh's dump is mame-dump.sh's of the same frames and script" ||
    fail "mame-trace.sh's dump"
trace "$work/tr0" -frames 2 -cpu :audiocpu=SP:2 -cpu :maincpu > /dev/null 2>&1 || fail "mame-trace.sh from power on"
[ "$(sed -n 2p "$work/tr0/trace-audiocpu.txt")" = "SP=0000 0000: nop" ] && [ "$(sed -n 2p "$work/tr0/trace-maincpu.txt")" = "0000: nop" ] &&
    ok "from power on, the registers are the sound CPU's from its first instruction (the debugger's first stop doesn't take them)" ||
    { fail "a trace from power on"; head -3 "$work/tr0"/trace-*.txt; }
set +e
FAKE_UNSTEADY=1 trace "$work/tru" -frames 2 > "$work/tru.txt" 2>&1; got=$?
set -e
[ $got = 1 ] && grep -q "dumped other bytes than the first" "$work/tru.txt" &&
    ok "mame-trace.sh fails when its runs don't dump the same (exit 1)" || { fail "unsteady runs: exit $got"; cat "$work/tru.txt"; }
(cd "$work/w" && trace "$work/trm" -frames 2 -cpu :maincpu -media cart "game one.col" -media exp sgm) > /dev/null 2>&1 &&
    grep -qxF -- "$cart" "$work/args.log" && [ "$(grep -A1 -x -- -exp "$work/args.log" | tail -n 1)" = sgm ] &&
    ! grep -qx -- -fullscreen "$work/args.log" && grep -qxF -- -nomaximize "$work/args.log" &&
    ok "mame-trace.sh -media: passed on to MAME, a file as a full path, still headless" ||
    { fail "mame-trace.sh -media"; cat "$work/args.log"; }
trace "$work/trd" -cpu none -dasm :maincpu 0x8000 0x800f > /dev/null 2>&1 && [ ! -e "$work/trd/trace-maincpu.txt" ] &&
    [ -s "$work/trd/dasm-maincpu-8000-800F.txt" ] && ok "mame-trace.sh -cpu none: the dasm only" || fail "mame-trace.sh -cpu none"
mkdir -p "$work/te"
set +e
FAKE_DEBUG=1 MC_TRACE="$here/trace.lua" MC_TRACE_CPUS=":maincpu=A:1 :audiocpu=SP:2" MC_DESC="$desc" MC_OUT="$work/te" MC_FRAMES=2 \
    "$work/lua_host" "$st/fake_mame.lua" "$here/dump.lua" > "$work/te.txt" 2>&1
MC_TRACE="$here/trace.lua" MC_TRACE_CPUS=":maincpu" MC_DESC="$desc" MC_OUT="$work/te" MC_FRAMES=2 \
    "$work/lua_host" "$st/fake_mame.lua" "$here/dump.lua" >> "$work/te.txt" 2>&1
set -e
grep -q "one CPU a run" "$work/te.txt" && grep -q "no debugger: MAME needs -debug -debugger none" "$work/te.txt" &&
    ok "trace.lua stops on registers for two CPUs in a run, and on a MAME without -debug" || { fail "trace.lua's checks"; cat "$work/te.txt"; }

# ---- mc_list: lists.bin's records, as test/host/host.c writes them
cat > "$work/lists.c" <<'CEOF'
#include "mame_compare.h"
int main(int argc, char **argv) {
    (void)argc;
    FILE *f = fopen(argv[1], "wb");
    const uint8_t a[3] = {0x9F, 0xBF, 0xDF}, b[2] = {0xFF, 0x00};
    mc_list(f, mc_frame_ms(1, 59736, 3579545), a, 3, 0);
    mc_list(f, mc_frame_ms(600, 59736, 3579545), b, 2, MC_LIST_CONTROLLER2 | MC_LIST_BACK_TO_BACK);
    return fclose(f) != 0;
}
CEOF
cc -std=c11 -Wall -Wextra -Werror -I"$here" "$work/lists.c" -o "$work/lists" && "$work/lists" "$work/lists.bin"
[ "$(od -An -tx1 -v "$work/lists.bin" | tr -s ' \n' '  ')" = " 46 00 00 03 00 10 00 00 00 9f bf df 46 01 00 02 00 1c 27 00 01 ff 00 " ] &&
    ok "mc_list: 'F' records, 16 ms after frame 1 and 10,012 after frame 600, controller 2 and back to back in the second" ||
    fail "mc_list: $(od -An -tx1 -v "$work/lists.bin")"

# ---- mc_script_load: 0 when it has the script, -1 when it can't read it
set +e; "$work/model" "$work/b" -script "$work/no-such-script.txt" 2> "$work/ns.txt"; got=$?; set -e
[ $got = 1 ] && grep -q "can't read" "$work/ns.txt" && ok "mc_script_load: a missing script is an error, not an empty one" ||
    fail "mc_script_load with no file: exit $got"

if [ $fails -gt 0 ]; then
    echo "mame-compare self-test: $fails failed"
    exit 1
fi
echo "mame-compare self-test: all passed"
