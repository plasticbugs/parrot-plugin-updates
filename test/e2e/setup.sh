#!/bin/sh
# test/e2e/setup.sh WORK -- the world test/e2e/test.sh runs Updates in, made in
# WORK from a copy of the plugins site and the Updates build:
#
#   WORK/site      the plugins site as tools/build_site.py builds it, plus
#                  Online Updater 0.2.3 (tagged online), a tiny test plugin
#                  (test.tiny 0.1.1) and an online one (test.lobby 0.1.0) in
#                  its registry, and firmware 1.21 in its firmware.json
#   WORK/shop      PARROTCART.UF2 for that firmware.json (random bytes: the
#                  app checks a file, it never runs it)
#   WORK/cardA.img FAT16, 8K clusters: CART.TXT says firmware 1.20; old
#                  versions, one plugin twice, a test build, a newer build,
#                  a plugin the site doesn't have, three .CVP files that
#                  can't be read, and macOS's ._ files
#   WORK/cardB.img exFAT: no CART.TXT, an old SMS, no ARCADE folder
#   WORK/cardC.img FAT32 in 512-byte clusters (a small card's), an old SMS
#   WORK/cardT.img FAT16: test.tiny 0.1.0 only (the power-cut sweep's)
#   WORK/cardP.img FAT16: Online Updater as built in /PLUGINS/MINE, with the
#                  Wi-Fi firmware at the end of its file (the Wi-Fi adapter's tests)
#   WORK/cardD.img the same in /PLUGINS, a byte of that firmware changed
#   WORK/cardO.img FAT16: Online Updater 0.2.2 in /PLUGINS, Tiny 0.1.0 in
#                  /PLUGINS/MINE
#
# Every plugin on the cards is one of the site's, its header changed where
# a test needs it (an older version, another ID) or cut short.
#
# PLUGINS_REPO is the plugins site's repository (default
# ../parrot-cart-plugins next to this one); it is copied (git archive), never
# changed. The Updates build must be there: ninja -C build.
set -e
here=$(cd "$(dirname "$0")" && pwd)
P=$(cd "$here/../.." && pwd)
E=${1:?usage: test/e2e/setup.sh WORK}
mkdir -p "$E"
E=$(cd "$E" && pwd)
repo=${PLUGINS_REPO:-$P/../parrot-cart-plugins}
[ -f "$repo/tools/build_site.py" ] || { echo "setup.sh: no plugins site at $repo (PLUGINS_REPO)" >&2; exit 2; }
[ -f "$P/build/updates.uf2" ] || { echo "setup.sh: build Updates first (ninja -C build)" >&2; exit 2; }
SD=$P/sdk/firmware/revc/sdplayer
rm -rf "$E/sitecopy" "$E/site" "$E/shop" "$E/cards" "$E"/card*.img
mkdir -p "$E/sitecopy" "$E/shop"
git -C "$repo" archive HEAD | tar -x -C "$E/sitecopy"
(cd "$E/sitecopy" && python3 tools/build_site.py --out _site >/dev/null)
mv "$E/sitecopy/_site" "$E/site"
rm -rf "$E/sitecopy"
mkdir -p "$E/site/plugins/parrotcart.updates"
python3 "$SD/mkcvp.py" "$P/build/updates.uf2" "$E/site/plugins/parrotcart.updates/UPDATES.CVP" --id parrotcart.updates \
    --name "Online Updater" --version 0.2.3 --by "Parrot Cart" --uses usb-host --icon "$P/src/icon.txt" --readme "$P/README.md" >/dev/null
python3 -I "$here/world.py" "$E" "$P/build/UPDATES.CVP"
sh "$P/tools/mkcard.sh" "$E/cards/A" "$E/cardA.img" fat16 mbr 64 8
sh "$P/tools/mkcard.sh" "$E/cards/B" "$E/cardB.img" exfat mbr 32
sh "$P/tools/mkcard.sh" "$E/cards/C" "$E/cardC.img" fat32 mbr 40
sh "$P/tools/mkcard.sh" "$E/cards/T" "$E/cardT.img" fat16 mbr 16 2
sh "$P/tools/mkcard.sh" "$E/cards/P" "$E/cardP.img" fat16 mbr 16 2
sh "$P/tools/mkcard.sh" "$E/cards/D" "$E/cardD.img" fat16 mbr 16 2
sh "$P/tools/mkcard.sh" "$E/cards/O" "$E/cardO.img" fat16 mbr 16 2
echo "test/e2e/setup.sh: $E"
