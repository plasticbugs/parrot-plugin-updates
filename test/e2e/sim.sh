#!/bin/sh
# test/e2e/sim.sh NAME IMAGE MS "SCRIPT" -- one run of Updates in the kit's
# simulator (sim/run.sh), headless, with the adapter's model on a socket and
# test/e2e/server.py up, as test/e2e/run.sh does for the console's model.
# Writes WORK/sim/NAME: card.img, screen.txt (the screen's rows), shot.png.
# CREDS=FILE: the adapter's saved network.
set -e
here=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$here/../.." && pwd)
W=${WORK:?WORK}
name=$1 img=$2 ms=$3 script=$4
out=$W/sim/$name
rm -rf "$out"; mkdir -p "$out"
cp -c "$img" "$out/card.img" 2>/dev/null || cp "$img" "$out/card.img"
[ -n "${CREDS:-}" ] && cp "$CREDS" "$out/creds"
port=${PORT:-18765}
cd "$out"                                   # (a socket's path must be short: net.sock here)
"$W/parrotwifi-model" --socket net.sock --log model.log --creds creds --join-ms 30 \
    --map "https://plasticbugs.github.io/parrot-cart-plugins/=http://127.0.0.1:$port/site/" \
    --map "https://github.com/=http://127.0.0.1:$port/gh/" \
    --map "https://release-assets.githubusercontent.com/=http://127.0.0.1:$port/" \
    --map "https://parrotcart.com/=http://127.0.0.1:$port/shop/" > model.out 2>&1 &
mpid=$!
i=0; while [ ! -S net.sock ] && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05 2>/dev/null || sleep 1; done
set +e
PC_NET=net.sock SDL_VIDEODRIVER=dummy sh "$P/sim/run.sh" "$P/src" --no-sanitize --define UPDATES_LOG \
    --headless --card card.img --ms "$ms" --script "$script" --shot shot.png > screen.txt 2> err.txt
rc=$?
set -e
kill $mpid 2>/dev/null; wait $mpid 2>/dev/null || true
echo "$rc" > rc
