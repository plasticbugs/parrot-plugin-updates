#!/bin/sh
# tools/lua32.sh SCRIPT.lua [ARG ...] -- a Lua script on this computer, in
# the cart's Lua: 5.4.8 with 32-bit numbers, the same libraries and the same
# limits (lua/test/lua32.c says what it adds). For a game's tests, its
# logic run fast, with lua/test/cartstub.lua in place of the cart's
# functions (docs/lua.md, "Testing a game"):
#
#   tools/lua32.sh test/game_test.lua
#
# Built the first time, and again when the runtime changes, into
# build-lua32/ (needs a C compiler: cc, or CC=...).
set -e
kit=$(cd "$(dirname "$0")/.." && { pwd -W 2>/dev/null || pwd; })
[ -n "$1" ] || { sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
bin=$kit/build-lua32/lua32
stale=0
[ -x "$bin" ] || stale=1
for f in lua/test/lua32.c lua/lua_vm.c lua/lua_libs.c lua/cvlua_conf.h lua/vendor/lua-5.4.8/luaconf.h \
         sdk/firmware/revc/sdk/cvfont.c; do
    if [ "$kit/$f" -nt "$bin" ]; then stale=1; fi
done
if [ $stale = 1 ]; then
    mkdir -p "$kit/build-lua32"
    ${CC:-cc} -std=gnu11 -O2 -w -I"$kit/lua" -I"$kit/lua/vendor/lua-5.4.8" -I"$kit/sdk/firmware/revc/sdk" \
        -DLUA32_HERE="\"$kit/lua/test\"" "$kit/lua/test/lua32.c" "$kit/lua/lua_vm.c" "$kit/lua/lua_libs.c" \
        -lm -o "$bin" || { echo "tools/lua32.sh: the build failed (it needs a C compiler: cc, or CC=...)" >&2; exit 2; }
fi
exec "$bin" "$@"
