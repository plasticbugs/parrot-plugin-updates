#!/bin/sh
# test/e2e/run.sh NAME IMAGE END_MS "SCRIPT" [model options...] -- one run of
# Updates in the console's model (test/host), with the Wi-Fi adapter's model
# on a socket and test/e2e/server.py up (test.sh starts it). The image is
# cloned to WORK/out/NAME/card.img first (CARD=keep: IMAGE itself is used).
# CREDS=FILE: the adapter's saved network; CUT=N: the power goes after N card
# writes. Prints NAME and the run's exit code (3: the power was cut).
set -e
W=${WORK:?WORK}
name=$1 img=$2 end=$3 script=$4; shift 4
out=$W/out/$name
rm -rf "$out"; mkdir -p "$out"
if [ "${CARD:-}" = keep ]; then card=$img; else cp -c "$img" "$out/card.img" 2>/dev/null || cp "$img" "$out/card.img"; card=$out/card.img; fi
port=${PORT:-18765}
cd "$out"                                   # (a socket's path must be short: net.sock here)
"$W/parrotwifi-model" --socket net.sock --log model.log \
    --map "https://plasticbugs.github.io/parrot-cart-plugins/=http://127.0.0.1:$port/site/" \
    --map "https://github.com/=http://127.0.0.1:$port/gh/" \
    --map "https://release-assets.githubusercontent.com/=http://127.0.0.1:$port/" \
    --map "https://parrotcart.com/=http://127.0.0.1:$port/shop/" \
    --creds "${CREDS:-$out/creds}" --join-ms 30 "$@" > model.out 2>&1 &
mpid=$!
i=0; while [ ! -S net.sock ] && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05 2>/dev/null || sleep 1; done
set +e
PC_CARD=$card PC_NET=net.sock PC_OUT=$out PC_END=$end PC_WALL=${WALL:-300} PC_SCRIPT="$script" \
    env ${CUT:+PC_CUT_WRITES=$CUT} "$W/updates-host" > screen.txt 2> stderr.txt
rc=$?
set -e
kill $mpid 2>/dev/null; wait $mpid 2>/dev/null || true
echo "$rc" > rc
