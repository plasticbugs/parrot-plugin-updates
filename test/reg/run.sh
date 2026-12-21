#!/bin/sh
# test/reg/run.sh -- src/reg.c's folders for new plugins (test/reg/reg_test.c),
# built for the Mac. Work in $TMPDIR/updates-reg.
set -e
here=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$here/../.." && pwd)
W=${TMPDIR:-/tmp}/updates-reg
mkdir -p "$W"
cc -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$P/src" -I"$P/sdk/firmware/revc/sdk" \
    "$here/reg_test.c" "$P/src/reg.c" "$P/src/json.c" -o "$W/reg_test"
"$W/reg_test"
