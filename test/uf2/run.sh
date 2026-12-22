#!/bin/sh
# test/uf2/run.sh -- src/uf2pick.c (test/uf2/uf2_test.c): which blocks of a UF2
# go to a Pico 2's bootloader, on made-up blocks and on pico/PARROTWIFI.UF2
# (and any UF2 named after it). Built for the Mac. Work in $TMPDIR/updates-uf2.
set -e
here=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$here/../.." && pwd)
W=${TMPDIR:-/tmp}/updates-uf2
mkdir -p "$W"
cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$P/src" \
    "$here/uf2_test.c" "$P/src/uf2pick.c" -o "$W/uf2_test"
"$W/uf2_test" "$P/pico/PARROTWIFI.UF2" "$@"
