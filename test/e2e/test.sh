#!/bin/sh
# test/e2e/test.sh [NAME ...] -- Updates end to end on the Mac: the app in the
# console's model (test/host), the Parrot Wi-Fi adapter's model
# (parrotwifi-model, from the parrot-wifi repository) on a socket, and a
# local copy of the plugins site, GitHub's release downloads and the shop's
# firmware file (server.py). Nothing goes on the network but 127.0.0.1.
#
#   wifi      no network saved: the Wi-Fi screen comes up, ParrotNet picked,
#             its password typed, and the lists as the site's Update page has
#             them (card A: old versions, a plugin twice, a test build, a
#             newer one, one the site doesn't have, three that can't be read)
#   install   card A, everything ticked: the updates, Updates itself and the
#             firmware; the site's NES cut off halfway (GitHub's copy is
#             used), both PC Engine copies with a byte changed (the old one
#             stays)
#   exfat     card B (exFAT, no CART.TXT): an arcade plugin added (its
#             folder made), the firmware, the SMS update
#   clusters  card C (FAT32, 512-byte clusters): the SMS can't be made, said so
#   cable     the adapter's cable pulled during a download, then # again
#   power     the power cut after each card write of an update in turn; the
#             card always has a whole plugin, and the next start finishes
#   sim       wifi and install again, in the kit's simulator (headless; needs
#             SDL3, and is skipped without it)
#
# Needs: the cart build (ninja -C build) and PLUGINS_REPO, the plugins site's
# repository (default ../parrot-cart-plugins). The adapter's model is the
# kit's copy in test/wifi (PARROTWIFI=DIR: a parrot-wifi checkout's instead);
# it fetches http from 127.0.0.1 only, so mbedTLS isn't needed.
# Work in $TMPDIR/updates-net.
set -e
here=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$here/../.." && pwd)
export WORK=${TMPDIR:-/tmp}/updates-net
mkdir -p "$WORK"
pw=${PARROTWIFI:-$P/test/wifi/model}
ONLY="$*"
wanted() { [ -z "$ONLY" ] && return 0; case " $ONLY " in *" $1 "*) return 0 ;; esac; return 1; }
status=0
fail() { echo "  FAIL: $*"; status=1; }

sh "$pw/host/build.sh" "$WORK/parrotwifi-model" >/dev/null
sh "$P/test/host/build.sh" "$P/src" "$WORK/updates-host" --define UPDATES_LOG
sh "$here/setup.sh" "$WORK" >/dev/null
sh "$here/serve.sh" stop; : > "$WORK/server.log"
sh "$here/serve.sh" start
trap 'sh "$here/serve.sh" stop' EXIT
check() { python3 -I "$here/check.py" "$@" > "$out/check.txt" || { cat "$out/check.txt"; fail "$name: the card"; }; }
says() { grep -qF -- "$1" "$out/screen.txt" || fail "$name: no \"$1\""; }
# (sh keeps a function's VAR=value prefixes set after it: CARD, CUT and CREDS go)
run() { name=$1; out=$WORK/out/$1; sh "$here/run.sh" "$@"; unset CARD CUT CREDS; }
A=$WORK/cards/A/PLUGINS

if wanted wifi || wanted install; then
    echo "wifi"
    run wifi "$WORK/cardA.img" 30000 "8000:joy=fire 8200:joy= 10000:type=parrot123\r 25000:snap=list"
    cp "$out/creds" "$WORK/creds" 2>/dev/null || fail "wifi: no network saved"
    for s in "Pick your network with the stick" "Password for ParrotNet" "> parrot123_" "Joined ParrotNet." \
             "We found 16 plugins on your SD card." "7 have updates." \
             "item Firmware|[x] Cart firmware            1.20 > 1.21|Your cart has firmware 1.20. The newest is 1.21." \
             "|[x] Updates                0.1.0 > 0.1.1|New: Faster card checks, and the Wi-Fi list sorted." \
             "item On the card twice|    Atari 7800" "item Newer than this site|    PSG Tracker" \
             "item Not on this site|    NES Info" "|PLUGINS/Test builds/MINE.CVP is a test build or from another place." \
             "item Can't be read|    BADID.CVP" "PLUGINS/ARCADE/DKONG.CVP: The file is cut short." \
             "PLUGINS/NOTES.CVP: It isn't a plugin." "PLUGINS/BADID.CVP: Its ID is bad." \
             "item Up to date|    Dragon's Lair" "A different build of this version." \
             "item Up to date|    Text Editor"; do says "$s"; done
fi

if wanted install; then
    echo "install"
    CREDS=$WORK/creds run install "$WORK/cardA.img" 120000 "15000:key=# 15200:key= 110000:snap=done"
    says "7 done, 1 didn't work."
    says "failed: PC Engine: The download didn't match this site's file, so we left your copy alone."
    says "The new Updates starts next time."
    grep -q "NES.CVP cut at" "$WORK/server.log" && grep -q "GET /objects/.*parrot-plugin-nes.* sent" "$WORK/server.log" ||
        fail "install: NES didn't come from GitHub after the cut"
    check "$out/card.img" "$WORK" clean fw parrotcart.updates=0.1.1 parrotcart.mastersystem=0.3.1 parrotcart.nes=0.5.1 \
        parrotcart.lua=0.1.10 parrotcart.mappy=0.1.9 parrotcart.zaxxon=0.1.2 "parrotcart.pce=file:$A/SYSTEMS/PCE.CVP" \
        "parrotcart.dlair=file:$A/ARCADE/DLAIR.CVP" "test.mine=file:$A/Test builds/MINE.CVP"
fi

if wanted exfat; then
    echo "exfat"
    CREDS=$WORK/creds run exfat-list "$WORK/cardB.img" 20000 ""
    says "Your cart's firmware is older than 1.21. The newest is 1.21."
    # the first plugin that goes in PLUGINS/ARCADE: the cursor goes down to it
    k=$(grep '^item ' "$out/screen.txt" | grep -n 'Goes in PLUGINS/ARCADE' | head -1 | cut -d: -f1)
    pick=$(grep '^item ' "$out/screen.txt" | sed -n "${k}p" | cut -d'|' -f2 | cut -c5- | sed 's/  .*//')
    id=$(python3 -I -c 'import json,sys; print([p["id"] for p in json.load(open(sys.argv[1]))["plugins"] if p["name"] == sys.argv[2]][0])' \
         "$WORK/site/registry.json" "$pick")
    s="" t=15000 i=0
    while [ $i -lt "$k" ]; do s="$s $t:joy=down $((t + 100)):joy="; t=$((t + 300)); i=$((i + 1)); done
    CREDS=$WORK/creds run exfat "$WORK/cardB.img" 100000 "$s $t:joy=fire $((t + 100)):joy= $((t + 1000)):key=# $((t + 1200)):key="
    says "Done. 3 files are new on your SD card."
    check "$out/card.img" "$WORK" clean fw parrotcart.mastersystem=0.3.1 "$id=$(python3 -I -c 'import json,sys; print([p["version"] for p in json.load(open(sys.argv[1]))["plugins"] if p["id"] == sys.argv[2]][0])' "$WORK/site/registry.json" "$id")" dir:/PLUGINS/ARCADE
    echo "  added $pick ($id)"
fi

if wanted clusters; then
    echo "clusters"
    CREDS=$WORK/creds run clusters "$WORK/cardC.img" 40000 "15000:key=# 15200:key="
    says "failed: SMS & Game Gear: The card's clusters are too small for this file."
    check "$out/card.img" "$WORK" clean "parrotcart.mastersystem=file:$WORK/cards/C/PLUGINS/SMS.CVP"
fi

if wanted cable; then
    echo "cable"
    # the cable goes 6000 bytes into Tiny's download, after the registry and firmware.json
    cut=$(($(wc -c < "$WORK/site/registry.json") + $(wc -c < "$WORK/site/firmware.json") + 6000))
    CREDS=$WORK/creds run cable "$WORK/cardT.img" 60000 "15000:key=# 15200:key= 30000:key=# 30200:key=" --cut-after $cut
    says "The Wi-Fi adapter was unplugged. Press #"
    says "Done. 1 file is new on your SD card."
    check "$out/card.img" "$WORK" clean test.tiny=0.1.1
fi

if wanted power; then
    echo "power"
    old=$WORK/cards/T/PLUGINS/TINY.CVP new=$WORK/site/plugins/test.tiny/TINY.CVP
    n=1 cuts=0
    while :; do
        CUT=$n CREDS=$WORK/creds run "power-$n" "$WORK/cardT.img" 40000 "15000:key=# 15200:key="
        [ "$(cat "$out/rc")" = 3 ] || break
        cuts=$((cuts + 1))
        # cut: the card has a whole plugin, old or new, that the menu can run
        python3 -I "$here/check.py" "$out/card.img" "$WORK" "test.tiny=any:$old,$new" > "$out/check-cut.txt" ||
            { cat "$out/check-cut.txt"; fail "power: cut after $n writes: no whole plugin"; }
        # the next start: Updates finishes or undoes it, and leaves one copy
        img=$out/card.img
        CARD=keep CREDS=$WORK/creds run "power-$n-after" "$img" 20000 ""
        check "$img" "$WORK" clean "test.tiny=one:$old,$new"
        rm -f "$img"
        n=$((n + 1))
    done
    echo "  $cuts cuts, each checked; then the update ran through"
    check "$out/card.img" "$WORK" clean test.tiny=0.1.1
    rm -f "$out/card.img"
fi

if wanted sim; then
    echo "sim"
    if ! pkg-config --exists sdl3 2>/dev/null; then
        echo "  skipped: no SDL3 (docs/simulator.md says how to get it)"
    else
        out=$WORK/sim/wifi; name=sim-wifi
        sh "$here/sim.sh" wifi "$WORK/cardA.img" 30000 "8000:joy=fire 8200:joy= 10000:type=parrot123\r"
        [ "$(cat "$out/rc")" = 0 ] || { tail -5 "$out/err.txt"; fail "sim-wifi: the run failed"; }
        says "Joined ParrotNet."; says "7 have updates."
        out=$WORK/sim/install; name=sim-install
        CREDS=$WORK/sim/wifi/creds sh "$here/sim.sh" install "$WORK/cardA.img" 120000 "15000:key=# 15200:key="
        [ "$(cat "$out/rc")" = 0 ] || { tail -5 "$out/err.txt"; fail "sim-install: the run failed"; }
        says "7 done, 1 didn't work."
        check "$out/card.img" "$WORK" clean fw parrotcart.updates=0.1.1 parrotcart.mastersystem=0.3.1 parrotcart.nes=0.5.1 \
            parrotcart.lua=0.1.10 parrotcart.mappy=0.1.9 parrotcart.zaxxon=0.1.2 "parrotcart.pce=file:$A/SYSTEMS/PCE.CVP"
        rm -f "$WORK/sim/wifi/card.img" "$out/card.img"
    fi
fi

[ $status = 0 ] && echo "test/e2e/test.sh: all passed" || echo "test/e2e/test.sh: FAILED"
exit $status
