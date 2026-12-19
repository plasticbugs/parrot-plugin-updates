#!/bin/sh
# test/lua-app.sh OUT [PLUGIN_DIR] -- a Lua app as a folder the builds on
# this computer take (test/host/build.sh, sim/run.sh): lua/'s runtime, with
# the app's scripts built in by tools/lua-embed.py, as parrotcart_lua()
# builds them in for the cart.
#
#   test/lua-app.sh OUT                     the app this folder's CMakeLists.txt makes
#   test/lua-app.sh OUT ../my-game          another plugin's (its folder, or its src/)
#   test/lua-app.sh OUT main.lua [FILE ...] these scripts, as the Lua plugin's features
#
# The scripts are parrotcart_lua()'s MAIN and FILES. OUT gets a copy of the
# CMakeLists.txt they came from, so the builds here read its features and
# its HOME from there (test/host/plugin.cmake). OUT is made again each time.
# On Windows the paths are ones its compiler and Python can read.
set -e
full() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }
kit=$(full "$(dirname "$0")/..")
out=$1
[ -n "$out" ] || { sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
shift
nl='
'
case "$1" in
    *.lua)
        [ -f "$1" ] || { echo "test/lua-app.sh: no script at $1" >&2; exit 2; }
        cmakelists=$kit/lua/CMakeLists.txt
        main=$(full "$(dirname "$1")")/$(basename "$1")
        shift
        files=
        for f in "$@"; do
            [ -f "$f" ] || { echo "test/lua-app.sh: no file at $f" >&2; exit 2; }
            files="$files$(full "$(dirname "$f")")/$(basename "$f")$nl"
        done ;;
    *)
        dir=$(full "${1:-$kit}") || exit 2
        lines=$(cmake -DPLUGIN_DIR="$dir" -DPLUGIN_LUA=1 -P "$kit/test/host/plugin.cmake")
        main=$(printf '%s\n' "$lines" | sed -n 's/^main //p')
        files=$(printf '%s\n' "$lines" | sed -n 's/^file //p')
        [ -n "$main" ] || { echo "test/lua-app.sh: $dir's CMakeLists.txt has no parrotcart_lua(... MAIN ...)" >&2; exit 2; }
        cmakelists=$dir/CMakeLists.txt
        [ -f "$cmakelists" ] && grep -q 'parrotcart_lua' "$cmakelists" || cmakelists=$dir/../CMakeLists.txt ;;
esac
# (OUT is removed first: only a folder this made, or an empty one)
if [ -d "$out" ] && [ ! -f "$out/app.h" ] && [ -n "$(ls -A "$out")" ]; then
    echo "test/lua-app.sh: $out has files this didn't make: give another folder" >&2; exit 2
fi
rm -rf "$out"
mkdir -p "$out"
out=$(full "$out")
IFS=$nl
# shellcheck disable=SC2086
python3 -I "$kit/tools/lua-embed.py" "$out/app.h" "$(dirname "$main")" "$main" $files
IFS=' 	'"$nl"
# the runtime's files, as cmake/parrotcart.cmake's parrotcart_lua() lists them
for f in api card heap port lua_vm lua_libs sdk_cvfont sdk_cvedit sdk_swzip; do
    echo "#include \"$kit/lua/$f.c\"" > "$out/$f.c"
done
printf '#define CVLUA_APP_HEADER "%s/app.h"\n#include "%s/lua/main.c"\n' "$out" "$kit" > "$out/main.c"
cp "$cmakelists" "$out/CMakeLists.txt"
