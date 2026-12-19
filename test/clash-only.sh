#!/bin/sh
# test/clash-only.sh OUTPUT STATUS -- for a run that allows colour clash
# (test/run.sh's PC_CLASH_OK, sim/test.sh's CLASH_OK): 0 if the run, which
# printed OUTPUT and ended with STATUS, passed or failed for colour clash
# alone (three colours in an 8-pixel run, where the console shows two). 1
# for anything more: another FAIL line, a sanitizer's report, a crash.
out=$1 code=$2
[ -f "$out" ] && [ -n "$code" ] || { echo "usage: test/clash-only.sh OUTPUT STATUS" >&2; exit 2; }
[ "$code" = 0 ] && exit 0
[ "$code" = 1 ] || exit 1
grep -q 'Sanitizer\|runtime error' "$out" && exit 1
grep -q 'FAIL at.*three colours' "$out" || exit 1
grep 'FAIL at' "$out" | grep -vq 'three colours' && exit 1
exit 0
