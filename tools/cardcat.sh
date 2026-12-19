#!/bin/sh
# tools/cardcat.sh IMAGE /PATH/ON/THE/CARD [OUT] -- a file out of a card
# image, read by the cart's file system code (fsro.c), with nothing mounted: to
# OUT, or to the standard output. A folder's path lists it instead, a line
# a file (its size, or "dir", and its full name).
#
# For a test that checks what a plugin wrote to the card image the models
# ran it on (PC_CARD=IMAGE: docs/testing.md):
#   tools/cardcat.sh "$out/card-fat32.cdr" /MYGAME/SAVE.DAT "$out/save.dat"
#   cmp "$out/save.dat" expected.dat
# FAT16, FAT32 and exFAT, in an MBR or GPT or none, as the cart reads them;
# on any system with a C compiler. The tool is built once, in
# $TMPDIR/parrotcart-cardcat.
set -e
kit=$(cd "$(dirname "$0")/.." && pwd)
[ $# -ge 2 ] && [ $# -le 3 ] || { echo "usage: tools/cardcat.sh IMAGE /PATH/ON/THE/CARD [OUT]" >&2; exit 2; }
sd=$kit/sdk/firmware/revc/sdplayer
bin=${TMPDIR:-/tmp}/parrotcart-cardcat/cardcat
src="$kit/tools/cardcat/cardcat.c $sd/fsro.c $sd/fsro.h"
# shellcheck disable=SC2086
if [ ! -x "$bin" ] || [ -n "$(find $src -newer "$bin" 2>/dev/null)" ]; then
    mkdir -p "$(dirname "$bin")"
    ${CC:-cc} -std=c11 -O1 -Wall -I"$sd" "$kit/tools/cardcat/cardcat.c" "$sd/fsro.c" -o "$bin.new"
    mv "$bin.new" "$bin"
fi
exec "$bin" "$@"
