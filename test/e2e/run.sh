#!/bin/sh
# test/e2e/run.sh NAME IMAGE END_MS "SCRIPT" [model options...] -- one run of
# Updates in the console's model (test/host), with the Wi-Fi adapter's model
# on a socket and test/e2e/server.py up (test.sh starts it). The image is
# cloned to WORK/out/NAME/card.img first (CARD=keep: IMAGE itself is used).
# CREDS=FILE: the adapter's saved network (copied: the run has its own,
# WORK/out/NAME/creds, which the Pico's bootloader model deletes if an update
# erases the flash it's kept in); CUT=N: the power goes after N card
# writes. The Pico (PICO_UF2, test/host/host.c):
#   NET=after      no adapter at the start: the model is the one that comes
#                  when the Pico's bootloader has the whole firmware
#   OLD="OPTIONS"  an older adapter at the start, a second model with these
#                  options (--protocol1 --fw-version 0.1.0); the first comes
#                  after its update; OLD_SITE=URL: where that older one
#                  fetches the plugins site from (a closed port: it can't
#                  reach the server)
#   PICO=boot|wrong|rp2040   a drive on the hub at the start; STICK=1 a USB stick
#   REALTIME=1     the console's clock kept to this computer's (a phone acting)
# Writes NAME's run's exit code to rc (3: the power was cut).
set -e
W=${WORK:?WORK}
name=$1 img=$2 end=$3 script=$4; shift 4
out=$W/out/$name
rm -rf "$out"; mkdir -p "$out"
if [ "${CARD:-}" = keep ]; then card=$img; else cp -c "$img" "$out/card.img" 2>/dev/null || cp "$img" "$out/card.img"; card=$out/card.img; fi
port=${PORT:-18765}
[ -n "${CREDS:-}" ] && cp "$CREDS" "$out/creds"
cd "$out"                                   # (a socket's path must be short: net.sock here)
"$W/parrotwifi-model" --socket net.sock --log model.log \
    --map "https://plasticbugs.github.io/parrot-cart-plugins/=http://127.0.0.1:$port/site/" \
    --map "https://github.com/=http://127.0.0.1:$port/gh/" \
    --map "https://release-assets.githubusercontent.com/=http://127.0.0.1:$port/" \
    --map "https://parrotcart.com/=http://127.0.0.1:$port/shop/" \
    --creds "$out/creds" --join-ms 30 "$@" > model.out 2>&1 &
mpid=$!
opid=
if [ -n "${OLD:-}" ]; then
    # shellcheck disable=SC2086
    "$W/parrotwifi-model" --socket old.sock --log old-model.log \
        --map "https://plasticbugs.github.io/parrot-cart-plugins/=${OLD_SITE:-http://127.0.0.1:$port/site/}" \
        --creds "$out/creds" --join-ms 30 --bootsel-log bootsel.log $OLD > old-model.out 2>&1 &
    opid=$!
fi
i=0; while { [ ! -S net.sock ] || { [ -n "$opid" ] && [ ! -S old.sock ]; }; } && [ $i -lt 100 ]; do i=$((i+1)); sleep 0.05 2>/dev/null || sleep 1; done
net=net.sock after=
if [ "${NET:-}" = after ]; then net= after=net.sock; fi
if [ -n "$opid" ]; then net=old.sock after=net.sock; fi
set +e
PC_CARD=$card PC_NET=$net PC_NET_AFTER=$after PC_PICO_CREDS=$out/creds PC_OUT=$out PC_END=$end PC_WALL=${WALL:-300} PC_SCRIPT="$script" \
    env ${CUT:+PC_CUT_WRITES=$CUT} ${PICO:+PC_PICO=$PICO} ${STICK:+PC_STICK=$STICK} ${REALTIME:+PC_REALTIME=$REALTIME} \
    "$W/updates-host" > screen.txt 2> stderr.txt
rc=$?
set -e
kill $mpid $opid 2>/dev/null; wait $mpid 2>/dev/null || true; [ -z "$opid" ] || wait "$opid" 2>/dev/null || true
echo "$rc" > rc
