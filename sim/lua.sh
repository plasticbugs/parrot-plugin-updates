#!/bin/sh
# sim/lua.sh SCRIPT.lua [options] -- a Lua script in the simulator: the Lua
# plugin (lua/) built for this computer and started as if the script had
# been opened from the cart's menu (docs/lua.md).
#
#   sim/lua.sh lua/examples/snake.lua     the script, in the editor: 4 runs it
#   sim/lua.sh game.lua --run             the script, run at once
#   sim/lua.sh mygame/src --run           a folder: its main.lua
#   sim/lua.sh game.lua --usb host        the simulator's own options follow
#
# The script's folder is the SD card, so require, file.read and saves find
# their files beside it, as they do in a folder on the real card. Give
# --card FOLDER to use another folder as the card: the script is then
# opened by its path from there. To type in the editor, press F2 twice: the
# keyboard is then the cart's USB keyboard. The other options are the
# simulator's (sim/run.sh src --help lists them).
#
# A Lua app, a separate plugin (tools/new-plugin.py --lua makes one):
#
#   sim/lua.sh .                          this folder's app (or src/, or another app's folder)
#   sim/lua.sh . --no-home                with a card that doesn't have the app's HOME yet
#
# It's built as the cart builds it, its scripts inside (test/lua-app.sh),
# and starts as it does from Apps. Its saves go to its HOME, the folder
# parrotcart_lua() names, on a separate card folder: build-sim/NAME-card,
# with HOME made in it (--no-home: removed, to see the app make it or do
# without), or the folder --card gives.
set -e
case "$1" in
    ""|-h|--help) sed -n '2,27p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
esac
full() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }
kit=$(full "$(dirname "$0")/..")
script=$1
shift
# a folder whose CMakeLists.txt (or the one above it) builds a Lua app
if [ -d "$script" ] && cmake -DPLUGIN_DIR="$(full "$script")" -DPLUGIN_LUA=1 -P "$kit/test/host/plugin.cmake" | grep -q '^main '; then
    dir=$(full "$script")
    name=$(basename "$dir")
    [ "$name" = src ] && name=$(basename "$(dirname "$dir")")
    home=$(cmake -DPLUGIN_DIR="$dir" -P "$kit/test/host/plugin.cmake" | tr ' ' '\n' | sed -n 's/^-DCVLUA_HOME="\(.*\)"$/\1/p' | sed 's/\\040/ /g')
    app=$kit/build-sim/lua-apps/$name
    "$kit/test/lua-app.sh" "$app" "$dir"
    # the card: --card's folder, or build-sim/NAME-card with HOME (made, or with --no-home removed)
    card= nohome=0 n=$#
    while [ $n -gt 0 ]; do
        a=$1; shift; n=$((n - 1))
        case "$a" in
            --card) card=$1; shift; n=$((n - 1)) ;;
            --no-home) nohome=1 ;;
            --run) ;;                   # (an app runs at once anyway)
            *) set -- "$@" "$a" ;;
        esac
    done
    if [ -z "$card" ]; then
        card=$kit/build-sim/$name-card
        mkdir -p "$card"
        if [ -n "$home" ] && [ "$home" != / ]; then
            if [ $nohome = 1 ]; then rm -rf "$card$home"; else mkdir -p "$card$home"; fi
        fi
    elif [ $nohome = 1 ]; then
        echo "sim/lua.sh: --no-home is for the card it makes: leave out --card" >&2; exit 2
    fi
    echo "sim/lua.sh: the app ${home:+(HOME $home) }with $card as the card"
    exec "$kit/sim/run.sh" "$app" --card "$card" "$@"
fi
[ -d "$script" ] && script=$script/main.lua
if [ "$1" = --run ]; then shift; export LUA_RUN=1; fi
[ -f "$script" ] || { echo "sim/lua.sh: no script at $script" >&2; exit 2; }
exec "$kit/sim/run.sh" "$kit/lua" --open "$script" "$@"
