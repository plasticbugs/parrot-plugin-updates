#!/bin/sh
# test/e2e/test.sh [NAME ...] -- Updates end to end on the Mac: the app in the
# console's model (test/host), the Parrot Wi-Fi adapter's model
# (parrotwifi-model, from the parrot-wifi repository) on a socket, and a
# local copy of the plugins site, GitHub's release downloads and the shop's
# firmware file (server.py). Nothing goes on the network but 127.0.0.1.
#
#   wifi      no network saved: Wi-Fi setup comes up, 1 for the TV's way,
#             ParrotNet picked, its password typed, and the lists as the site's Update page has
#             them (card A: old versions, a plugin twice, a test build, a
#             newer one, one the site doesn't have, three that can't be read)
#   install   card A, everything ticked: the updates, Updates itself and the
#             firmware; the site's NES cut off halfway (GitHub's copy is
#             used), both PC Engine copies with a byte changed (the old one
#             stays)
#   pages     the five pages, with the stick and a USB keyboard's arrows, 0
#             back to Home, Help's own pages; and the cart's firmware alone
#             from the Cart page, every plugin left as it was
#   exfat     card B (exFAT, no CART.TXT): an arcade plugin added (its
#             folder made), the firmware, the SMS update
#   clusters  card C (FAT32, 512-byte clusters): the SMS can't be made, said so
#   cable     the adapter's cable pulled during a download, then # again
#   power     the power cut after each card write of an update in turn; the
#             card always has a whole plugin, and the next start finishes
#   online    card O: Online Updater (tagged online) updated where it is,
#             in /PLUGINS; Tiny updated where it is, in /PLUGINS/MINE; a new
#             online plugin put in /PLUGINS, as registry.json's card_folders
#             (or the table built in, with none) has no folder for it
#   sim       wifi and install again, in the kit's simulator (headless; needs
#             SDL3, and is skipped without it)
# The Wi-Fi adapter (PICO_UF2; card P is Online Updater alone, with the
# Wi-Fi firmware at the end of its file):
#   phone     no network saved: setup's network, a phone on its page
#             (phone.py) picks ParrotNet and sends its password, and the TV
#             follows it to the lists (in real time: 12 s)
#   pagecode  an iPhone joined from its camera: iOS's own check (redirected,
#             then a look at the page) opens no page, so the TV's code turns
#             into the page's address (read back by macOS) and says to tap
#             the network in the phone's Wi-Fi settings
#   fresh     a new Pico in its bootloader and a USB stick: yes, the
#             firmware goes on, the adapter starts, setup comes up with
#             its QR code (read back by macOS), and the stick is untouched
#   notnow    a new Pico, and "Not now" (the button, then 0): nothing written
#   pulled    the Pico pulled out halfway through, plugged in again: done
#   refused   a 2E8A:000F drive that isn't a Pico 2, then an RP2040: left alone
#   damaged   card D, a byte of the firmware changed: nothing written
#   noradio   the Pico is a Pico 2 with no Wi-Fi chip: said so
#   update    adapters older than the firmware here (Parrot Wi-Fi 0.2.0,
#             0.2.1, 0.2.2): 4, it restarts in its bootloader (BOOTSEL), the
#             new firmware goes on, its saved network kept (the bootloader's
#             model erases it, as an RP2350 A2 does, if a block lands in the
#             flash it's kept in), and the list comes after
#   route     an adapter that can't reach the server (as Parrot Wi-Fi 0.2.0
#             to 0.2.2 can't after their setup network was up): one older
#             than 0.2.3 says to press 4, and its update gets the list; one
#             on 0.2.3 says to press 2
#   keys      4, 0, 2 and 1 while the list of plugins downloads (slowly):
#             each goes at once, the download stopped, and the list comes
#             whole in the end
#   button    Parrot Wi-Fi 0.1.0 (no BOOTSEL): unplugged, plugged in with its
#             button held, updated
#   usbpage   key 9's USB page: the hub, the adapter, a 2E8A:000F drive and
#             a USB stick (left alone: never set up as a drive), the adapter's
#             HELLO; then Parrot Wi-Fi 0.1.0, asked again as protocol 1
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
# (sh keeps a function's VAR=value prefixes set after it: they go)
# (and every run: no words cut short on the screen, src/main.c's "CUT" lines)
run() {
    name=$1; out=$WORK/out/$1; sh "$here/run.sh" "$@"; unset CARD CUT CREDS NET OLD OLD_SITE PICO STICK REALTIME WALL
    ! grep -q '^CUT ' "$out/screen.txt" || fail "$name: words cut short: $(grep '^CUT ' "$out/screen.txt" | head -2)"
}
A=$WORK/cards/A/PLUGINS

if wanted wifi || wanted install; then
    echo "wifi"
    run wifi "$WORK/cardA.img" 30000 "6000:key=1 6200:key= 8000:joy=fire 8200:joy= 10000:type=parrot123\r 25000:snap=list"
    cp "$out/creds" "$WORK/creds" 2>/dev/null || fail "wifi: no network saved"
    for s in "Set up your Wi-Fi" "With your phone:" "Pick yours with the stick" "Type the password for ParrotNet." "parrot123_" "Joined ParrotNet." \
             "We found 16 plugins on your SD card." "8 updates" \
             "item Firmware|[x] Cart firmware            1.20 > 1.21|Your cart has firmware 1.20. The newest is 1.21." \
             "|[x] Online Updater         0.3.3 > 0.3.4|New: Faster card checks, and the Wi-Fi list sorted." \
             "item On the card twice|    Atari 7800" "item Newer than ours|    PSG Tracker" \
             "item From other places|    NES Info" "|PLUGINS/Test builds/MINE.CVP is a test build or from another place." \
             "item Can't be read|    BADID.CVP" "PLUGINS/ARCADE/DKONG.CVP: The file is cut short." \
             "PLUGINS/NOTES.CVP: It isn't a plugin." "PLUGINS/BADID.CVP: Its ID is bad." \
             "item Up to date|    Dragon's Lair" "A different build of this version." \
             "item Up to date|    Text Editor"; do says "$s"; done
fi

if wanted install; then
    echo "install"
    CREDS=$WORK/creds run install "$WORK/cardA.img" 120000 "15000:key=# 15200:key= 110000:snap=done"
    says "7 done, 1 didn't work."
    says "failed: PC Engine: The download didn't check out, so we didn't use it."
    says "7 done, 1 didn't work. The new updater"; says "starts next time."
    grep -q "NES.CVP cut at" "$WORK/server.log" && grep -q "GET /objects/.*parrot-plugin-nes.* sent" "$WORK/server.log" ||
        fail "install: NES didn't come from GitHub after the cut"
    check "$out/card.img" "$WORK" clean fw parrotcart.updates=0.3.4 parrotcart.mastersystem=0.3.1 parrotcart.nes=0.6.0 \
        parrotcart.lua=0.1.10 parrotcart.mappy=0.1.9 parrotcart.zaxxon=0.1.2 "parrotcart.pce=file:$A/SYSTEMS/PCE.CVP" \
        "parrotcart.dlair=file:$A/ARCADE/DLAIR.CVP" "test.mine=file:$A/Test builds/MINE.CVP" \
        has:/PLUGINS/UPDATES.CVP
fi

if wanted pages; then
    echo "pages"
    [ -s "$WORK/creds" ] || fail "pages: run wifi first (its saved network)"
    CREDS=$WORK/creds run pages "$WORK/cardA.img" 90000 "15000:joy=right 15100:joy= 15500:keydown=4F 15600:keyup=4F \
        16000:joy=right 16100:joy= 16500:joy=right 16600:joy= 17000:joy=down 17100:joy= 17500:joy=fire 17600:joy= \
        18000:key=0 18200:key= 18500:joy=left 18600:joy= 19000:key=0 19200:key= 19500:joy=right 19600:joy= \
        20000:joy=right 20100:joy= 20500:joy=fire 20600:joy="
    n=0
    for s in "8 updates" "Install 8 ticked" "New firmware" "Change Wi-Fi" "Hello!" "Plugins are the games and" "Your cart"; do
        t=$(awk -v s="$s" -v n="$n" '$1 >= n && index($0, s) { print $1; exit }' "$out/screen.txt")
        [ -n "$t" ] || { fail "pages: no \"$s\" after $n ms"; break; }
        n=$t
    done
    says "1 of 1"; ! grep -q "|1 of 8" "$out/screen.txt" || fail "pages: the Cart page installed more than the firmware"
    says "Done. 1 file is new on your SD card."; says "Ready"
    says "The new firmware is on your SD card. Press RESET."
    check "$out/card.img" "$WORK" clean fw "parrotcart.lua=file:$A/LUA.CVP" "parrotcart.nes=file:$A/SYSTEMS/NES.CVP" \
        "parrotcart.updates=file:$A/UPDATES.CVP"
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
    s="15000:joy=right 15100:joy=" t=15300 i=0            # (Home, then Plugins)
    while [ $i -lt "$k" ]; do s="$s $t:joy=down $((t + 100)):joy="; t=$((t + 300)); i=$((i + 1)); done
    CREDS=$WORK/creds run exfat "$WORK/cardB.img" 100000 "$s $t:joy=fire $((t + 100)):joy= $((t + 1000)):key=# $((t + 1200)):key="
    says "Done. 3 files are new on your SD card."
    check "$out/card.img" "$WORK" clean fw parrotcart.mastersystem=0.3.1 "$id=$(python3 -I -c 'import json,sys; print([p["version"] for p in json.load(open(sys.argv[1]))["plugins"] if p["id"] == sys.argv[2]][0])' "$WORK/site/registry.json" "$id")" dir:/PLUGINS/ARCADE
    echo "  added $pick ($id)"
fi

if wanted online; then
    echo "online"
    if grep -q '"card_folders"' "$WORK/site/registry.json"; then echo "  registry.json has card_folders"
    else echo "  registry.json has no card_folders: the table built in"; fi
    CREDS=$WORK/creds run online-list "$WORK/cardO.img" 20000 ""
    says "We found 2 plugins on your SD card."; says "2 updates"
    k=$(grep '^item ' "$out/screen.txt" | grep -n '|\[ \] Lobby Test ' | head -1 | cut -d: -f1)
    grep '^item ' "$out/screen.txt" | sed -n "${k:-0}p" | grep -q 'Goes in PLUGINS\. ' || fail "online: Lobby Test doesn't go in PLUGINS"
    s="15000:joy=right 15100:joy=" t=15300 i=0            # (Home, then Plugins)
    while [ $i -lt "$k" ]; do s="$s $t:joy=down $((t + 100)):joy="; t=$((t + 300)); i=$((i + 1)); done
    CREDS=$WORK/creds run online "$WORK/cardO.img" 100000 "$s $t:joy=fire $((t + 100)):joy= $((t + 1000)):key=# $((t + 1200)):key="
    says "The new updater starts next time."
    check "$out/card.img" "$WORK" clean parrotcart.updates=0.3.4 test.tiny=0.1.1 test.lobby=0.1.0 \
        has:/PLUGINS/UPDATES.CVP has:/PLUGINS/MINE/TINY.CVP nofile:/PLUGINS/TINY.CVP has:/PLUGINS/LOBBY.CVP
fi

if wanted clusters; then
    echo "clusters"
    CREDS=$WORK/creds run clusters "$WORK/cardC.img" 40000 "15000:key=# 15200:key="
    says "failed: SMS & Game Gear: The card's clusters are too small for it. Format the card with 32 KB clusters."
    check "$out/card.img" "$WORK" clean "parrotcart.mastersystem=file:$WORK/cards/C/PLUGINS/SMS.CVP"
fi

if wanted cable; then
    echo "cable"
    # the cable goes 6000 bytes into Tiny's download, after the registry and firmware.json
    cut=$(($(wc -c < "$WORK/site/registry.json") + $(wc -c < "$WORK/site/firmware.json") + 6000))
    CREDS=$WORK/creds run cable "$WORK/cardT.img" 60000 "15000:key=# 15200:key= 30000:key=# 30200:key=" --cut-after $cut
    says "The Wi-Fi adapter was unplugged. Press #"
    says "Done. 1 file is new on your SD card."; says "All done!"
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

# ---- the Wi-Fi adapter ----
uf2=$P/pico/PARROTWIFI.UF2
pwv=$(sed -n 's/^#define PW_UF2_VERSION "\(.*\)"$/\1/p' "$P/src/firmware.h")     # its version
# the adapter's saved network is still there after the Pico's update (the
# model of its bootloader deletes it if a block lands in the flash it's kept in)
kept() {
    ! grep -q "saved network was erased" "$out/log.txt" || fail "$name: the update erased the adapter's saved network"
    [ -s "$out/creds" ] || fail "$name: no network saved after the update"
}
# the QR code on the TV (PC_OUT/NAME.png), read by macOS as a phone's camera
# reads it: the setup network the screen shows, and its password
qr_check() {
    net=$(grep -E '^ *[0-9]+ +91\|ParrotCart-' "$out/screen.txt" | tail -1 | sed 's/.*| *//')
    pw=$(grep -E '^ *[0-9]+ +107\|[a-z2-9]{8}$' "$out/screen.txt" | tail -1 | sed 's/.*| *//')
    [ -n "$net" ] && [ -n "$pw" ] || { fail "$name: no setup network on the screen"; return; }
    if command -v swift >/dev/null 2>&1; then
        got=$(swift "$P/test/qr/decode.swift" "$out/$1.png" 2>/dev/null)
        if [ "$got" = "WIFI:T:WPA;S:$net;P:$pw;;" ]; then echo "  the QR code reads $got"; else fail "$name: the QR code reads \"$got\""; fi
    else
        echo "  (no swift: the QR code wasn't read back)"
    fi
}
stick_ok() { grep -q "the USB stick was read 0 times and written 0 times" "$out/log.txt" || fail "$name: the USB stick was touched"; }
given() { cmp -s "$out/pico.uf2" "$uf2" || fail "$name: the Pico wasn't given PARROTWIFI.UF2 whole"; }

if wanted phone; then
    echo "phone"
    rm -f "$WORK/phone.log"
    python3 -I "$here/phone.py" 18766 ParrotNet parrot123 "$WORK/phone.log" &
    ppid=$!
    REALTIME=1 WALL=120 run phone "$WORK/cardA.img" 12000 "" --setup-port 18766
    wait $ppid 2>/dev/null || fail "phone: the phone didn't get through (phone.log)"
    cp "$WORK/phone.log" "$out/phone.log"
    for s in "Set up your Wi-Fi" "With your phone:" "Pick your network on" \
             "Joining ParrotNet..." "Online through ParrotNet." "Joined ParrotNet. The adapter remembers" "8 updates"; do says "$s"; done
    [ -s "$out/creds" ] || fail "phone: no network saved"
    ! grep -q parrot123 "$out/screen.txt" "$out/log.txt" || fail "phone: the password came to the cart"
fi

if wanted pagecode; then
    echo "pagecode"
    rm -f "$WORK/probe.log"
    python3 -I "$here/probe.py" 18767 "$WORK/probe.log" &
    ppid=$!
    REALTIME=1 WALL=60 run pagecode "$WORK/cardA.img" 12000 "11000:snap=page" --setup-port 18767
    wait $ppid 2>/dev/null || fail "pagecode: iOS's check didn't get through (probe.log)"
    cp "$WORK/probe.log" "$out/probe.log"
    for s in "Set up your Wi-Fi" "With your phone:" "Scan the code again" "If the page doesn't" "your phone's Wi-Fi" \
             "127.0.0.1:18767 in"; do says "$s"; done
    ! grep -q "Pick your network on" "$out/screen.txt" || fail "pagecode: the TV said the page was open"
    if command -v swift >/dev/null 2>&1; then
        got=$(swift "$P/test/qr/decode.swift" "$out/page.png" 2>/dev/null)
        if [ "$got" = "http://127.0.0.1:18767/" ]; then echo "  the QR code reads $got"; else fail "pagecode: the QR code reads \"$got\""; fi
    else
        echo "  (no swift: the QR code wasn't read back)"
    fi
fi

if wanted fresh; then
    echo "fresh"
    NET=after PICO=boot STICK=1 run fresh "$WORK/cardP.img" 20000 "3000:joy=fire 3200:joy= 15000:snap=setup"
    for s in "We found a Pico" "Set up this Pico as your Wi-Fi adapter?" "Checking the firmware..." "0%" \
             "Writing Parrot Wi-Fi $pwv" "The adapter has Parrot Wi-Fi $pwv now." "With your phone:" "Its password:"; do says "$s"; done
    given; stick_ok; qr_check setup
fi

if wanted notnow; then
    echo "notnow"
    NET=after PICO=boot run notnow "$WORK/cardP.img" 6000 "3000:joy=right 3100:joy= 3500:joy=fire 3600:joy="
    says "Not now"; says "Get online"
    [ ! -e "$out/pico.uf2" ] || fail "notnow: the Pico was written to"
    NET=after PICO=boot run notnow-key "$WORK/cardP.img" 6000 "3000:key=0 3200:key="
    says "Get online"
    [ ! -e "$out/pico.uf2" ] || fail "notnow-key: the Pico was written to"
fi

if wanted pulled; then
    echo "pulled"
    NET=after PICO=boot run pulled "$WORK/cardP.img" 20000 "3000:joy=fire 3200:joy= 5000:pico=off 6500:pico=boot"
    says "The Pico was unplugged before the end."
    says "The adapter has Parrot Wi-Fi $pwv now."
    grep -q "the Pico was pulled out" "$out/log.txt" || fail "pulled: the Pico wasn't pulled out while it was written"
    given
fi

if wanted refused; then
    echo "refused"
    NET=after PICO=wrong STICK=1 run refused "$WORK/cardP.img" 8000 "4000:pico=rp2040"
    says "This drive isn't a Pico 2. We left it"
    says "This is an older Pico. Use a Pico 2 W."
    [ ! -e "$out/pico.uf2" ] || fail "refused: something was written to a drive"
    ! grep -q "Set up this Pico" "$out/screen.txt" || fail "refused: it offered to set the drive up"
    stick_ok
fi

if wanted usbpage; then
    echo "usbpage"
    PICO=wrong STICK=1 run usbpage "$WORK/cardP.img" 5000 "3000:key=9 3200:key="
    for s in "USB devices" "Addr VID:PID    Hub Port  Set up" "  9  05E3:0610   0    0   yes" \
             "  1  2E8A:000F   9    1   yes" "  2  0781:5583   9    2   yes" "  3  2E8A:10FF   9    3   yes" \
             "Drives: 1 set up, 0 gone" "Left alone: 1, last 0781:5583" "Adapter: answered, HELLO 1" \
             "Its port: came 1, went 0, now 1" "Parrot Wi-Fi $pwv, protocol 2, 0x0FFB" "Pico: not an RP2350" \
             "9 Back"; do says "$s"; done
    stick_ok
    OLD="--protocol1 --fw-version 0.1.0" run usbpage-old "$WORK/cardP.img" 5000 "3000:key=9 3200:key="
    for s in "Adapter: answered, HELLO 2, protocol 1" "Parrot Wi-Fi 0.1.0, protocol 1, 0x0000" "Pico: none"; do says "$s"; done
fi

if wanted damaged; then
    echo "damaged"
    NET=after PICO=boot run damaged "$WORK/cardD.img" 10000 "3000:joy=fire 3200:joy="
    says "The Wi-Fi firmware in UPDATES.CVP on the card is damaged. Copy Online Updater to the card again."
    [ ! -e "$out/pico.uf2" ] || fail "damaged: the Pico was written to"
fi

if wanted noradio; then
    echo "noradio"
    NET=after PICO=boot run noradio "$WORK/cardP.img" 14000 "3000:joy=fire 3200:joy= 10000:joy=fire 10200:joy=" --no-radio
    says "This Pico has no Wi-Fi."; says "You need a Pico 2 W."
    says "Not a Pico 2 W"
    ! grep -q "With your phone:" "$out/screen.txt" || fail "noradio: setup came up"
    given
fi

if wanted update; then
    echo "update"
    [ -s "$WORK/creds" ] || fail "update: run wifi first (its saved network)"
    for v in 0.2.0 0.2.1 0.2.2; do
        [ "$v" = "$pwv" ] && continue
        # (the adapter's model as that version answered: its features too)
        # (in real time, as route is: the model's clock would run past the old adapter's answers)
        REALTIME=1 CREDS=$WORK/creds OLD="--act-as $v" run "update-$v" "$WORK/cardP.img" 20000 "6000:key=4 6200:key= 7000:joy=fire 7200:joy="
        for s in "$v > $pwv" "Your adapter has $v." \
                 "The adapter is restarting." "Writing Parrot Wi-Fi $pwv" \
                 "The adapter has Parrot Wi-Fi $pwv now."; do says "$s"; done
        [ -s "$out/bootsel.log" ] || fail "update: $v wasn't sent to its bootloader"
        grep -q "the adapter restarted in its USB bootloader" "$out/log.txt" || fail "update: $v: no bootloader after BOOTSEL"
        given; kept
        says "  8|ParrotNet"
    done
fi

if wanted route; then
    echo "route"
    [ -s "$WORK/creds" ] || fail "route: run wifi first (its saved network)"
    # (port 9 here: nothing listens, so each connect is refused)
    REALTIME=1 CREDS=$WORK/creds OLD="--act-as 0.2.2" OLD_SITE=http://127.0.0.1:9/site/ run route "$WORK/cardP.img" 24000 \
        "6000:key=4 6200:key= 7000:joy=fire 7200:joy="
    for s in "We couldn't get the list. Couldn't reach" "the server. Press 4 to fix it." "Update adapter" \
             "Writing Parrot Wi-Fi $pwv" "The adapter has Parrot Wi-Fi $pwv now." "1 update"; do says "$s"; done
    ! grep -q "Press 2 to try again" "$out/screen.txt" || fail "route: it said to press 2, not 4"
    ! awk '$1 >= 6000 && $1 < 7000' "$out/screen.txt" | grep -q "Press 4" || fail "route: \"Press 4\" stayed on after 4"
    given; kept
    REALTIME=1 CREDS=$WORK/creds OLD="--fw-version $pwv" OLD_SITE=http://127.0.0.1:9/site/ run route-new "$WORK/cardP.img" 8000 ""
    for s in "We couldn't get the list. Couldn't reach" "Press 2 to try again."; do says "$s"; done
    ! grep -q "Press 4" "$out/screen.txt" || fail "route-new: it said to press 4 to an adapter on $pwv"
fi

# when a row first showed s (ms), or 999999
first() { awk -v s="$1" 'index($0, s) { print $1; found = 1; exit } END { if (!found) print 999999 }' "$out/screen.txt"; }
if wanted keys; then
    echo "keys"
    [ -s "$WORK/creds" ] || fail "keys: run wifi first (its saved network)"
    # (an adapter older than the firmware here, so 4 is offered; the site at 20 KB/s, so the list takes ~10 s)
    old=0.2.1; [ "$pwv" = 0.2.1 ] && old=0.2.0
    REALTIME=1 WALL=120 CREDS=$WORK/creds OLD="--act-as $old --rate 20000" run keys "$WORK/cardP.img" 32000 \
        "6000:key=4 6200:key= 7000:key=0 7200:key= 9000:key=2 9200:key= 11000:key=1 11200:key= 12000:key=0 12200:key="
    t=$(first "Getting the list of plugins..."); [ "$t" -lt 6000 ] || fail "keys: the list wasn't downloading at 6 s ($t)"
    t=$(first "Update it now?"); [ "$t" -lt 6300 ] || fail "keys: 4 didn't go at once ($t ms)"
    t=$(awk '$1 >= 9000 && index($0, "Reading the SD card...") { print $1; exit }' "$out/screen.txt")
    [ -n "$t" ] && [ "$t" -lt 9300 ] || fail "keys: 2 didn't go at once (${t:-never})"
    t=$(awk '$1 >= 11000 && index($0, "Set up your Wi-Fi") { print $1; exit }' "$out/screen.txt")
    [ -n "$t" ] && [ "$t" -lt 11300 ] || fail "keys: 1 didn't go at once (${t:-never})"
    n=$(grep -c " in  06 GET " "$out/old-model.log" || true); c=$(grep -c "get: CANCELLED" "$out/old-model.log" || true)
    [ "$n" = 5 ] && [ "$c" = 3 ] || fail "keys: $n GETs and $c stopped, not 5 and 3 (the list, again after each key, and firmware.json)"
    ! grep -q "We couldn't get the list\|didn't read\|adapter is busy" "$out/screen.txt" || fail "keys: an error after a key: $(grep "couldn't get\|didn't read\|adapter is busy" "$out/screen.txt" | head -1)"
    says "We found 1 plugin on your SD card."; says "1 update"
fi

if wanted button; then
    echo "button"
    [ -s "$WORK/creds" ] || fail "button: run wifi first (its saved network)"
    CREDS=$WORK/creds OLD="--protocol1 --fw-version 0.1.0" run button "$WORK/cardP.img" 30000 \
        "12000:key=4 12200:key= 13000:joy=fire 13200:joy= 15000:net=off 17000:pico=boot"
    for s in "Your adapter has 0.1.0." "Hold the button on the Pico." \
             "Writing Parrot Wi-Fi $pwv" "The adapter has Parrot Wi-Fi $pwv now."; do says "$s"; done
    [ ! -s "$out/bootsel.log" ] || fail "button: BOOTSEL went to Parrot Wi-Fi 0.1.0"
    given
fi

if wanted sim; then
    echo "sim"
    if ! pkg-config --exists sdl3 2>/dev/null; then
        echo "  skipped: no SDL3 (docs/simulator.md says how to get it)"
    else
        out=$WORK/sim/wifi; name=sim-wifi
        sh "$here/sim.sh" wifi "$WORK/cardA.img" 30000 "6000:key=1 6200:key= 9000:joy=fire 9200:joy= 11000:type=parrot123\r"
        [ "$(cat "$out/rc")" = 0 ] || { tail -5 "$out/err.txt"; fail "sim-wifi: the run failed"; }
        says "Joined ParrotNet."; says "8 updates"
        out=$WORK/sim/install; name=sim-install
        CREDS=$WORK/sim/wifi/creds sh "$here/sim.sh" install "$WORK/cardA.img" 120000 "15000:key=# 15200:key="
        [ "$(cat "$out/rc")" = 0 ] || { tail -5 "$out/err.txt"; fail "sim-install: the run failed"; }
        says "7 done, 1 didn't work."
        check "$out/card.img" "$WORK" clean fw parrotcart.updates=0.3.4 parrotcart.mastersystem=0.3.1 parrotcart.nes=0.6.0 \
            parrotcart.lua=0.1.10 parrotcart.mappy=0.1.9 parrotcart.zaxxon=0.1.2 "parrotcart.pce=file:$A/SYSTEMS/PCE.CVP"
        rm -f "$WORK/sim/wifi/card.img" "$out/card.img"
    fi
fi

[ $status = 0 ] && echo "test/e2e/test.sh: all passed" || echo "test/e2e/test.sh: FAILED"
exit $status
