#!/bin/sh
# test/qr/run.sh -- src/qr.c's codes read back by macOS's own QR reader
# (test/qr/decode.swift): texts of every length that picks a version from
# 1 to 6, the setup network's text among them. Needs swift (Xcode's
# command line tools); skipped without it. Work in $TMPDIR/updates-qr.
set -e
here=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$here/../.." && pwd)
W=${TMPDIR:-/tmp}/updates-qr
rm -rf "$W"; mkdir -p "$W/png"
cc -std=c11 -O1 -Wall -Wextra -Werror -I"$P/src" "$here/qr_test.c" "$P/src/qr.c" -lz -o "$W/qr_test"
python3 -I - "$W/lines.txt" <<'PY'
import random, sys
r = random.Random(5)
abc = 'abcdefghjkmnpqrstuvwxyz23456789'
lines = ['WIFI:T:WPA;S:ParrotCart-%04X;P:%s;;' % (r.randrange(65536), ''.join(r.choice(abc) for _ in range(8))) for _ in range(6)]
for n in (1, 14, 15, 26, 27, 42, 43, 62, 63, 84, 85, 106):    # each version's ends
    lines.append(''.join(r.choice('ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .:;-') for _ in range(n)))
lines.append('x' * 107)                                        # too long for version 6
open(sys.argv[1], 'w').write('\n'.join(lines) + '\n')
PY
"$W/qr_test" "$W/lines.txt" "$W/png" > "$W/made.txt"
if ! command -v swift >/dev/null 2>&1; then echo "qr: $(grep -c version "$W/made.txt") codes made; skipped reading them back (no swift)"; exit 0; fi
n=$(grep -c '' "$W/lines.txt")
pngs=""; k=1
while [ $k -lt "$n" ]; do pngs="$pngs $W/png/$k.png"; k=$((k + 1)); done
# shellcheck disable=SC2086
swift "$here/decode.swift" $pngs > "$W/read.txt"
bad=0; k=1
while [ $k -lt "$n" ]; do
    want=$(sed -n "${k}p" "$W/lines.txt"); got=$(sed -n "${k}p" "$W/read.txt")
    v=$(sed -n "${k}p" "$W/made.txt" | sed 's/.* //')
    if [ "$want" = "$got" ]; then echo "  ${#want} bytes, version $v: read back"; else echo "  FAIL: ${#want} bytes, version $v: read \"$got\""; bad=1; fi
    k=$((k + 1))
done
grep -q "^$n too long" "$W/made.txt" || { echo "  FAIL: 107 bytes made a code"; bad=1; }
[ $bad = 0 ] && echo "qr: all read back" || { echo "qr: FAILED"; exit 1; }
