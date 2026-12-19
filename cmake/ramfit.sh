#!/bin/sh
# cmake/ramfit.sh OBJDUMP NAME -- LINK-COMMAND...
#
# A plugin's link (cmake/parrotcart.cmake runs every plugin's link through
# this), then how much of the cart's RAM it leaves. The plugin's code, its
# constants, its data and its .bss must all end below 0x2007EC00, where
# the cart keeps the launch block (sdk/reserve.ld), so after each link it
# prints what each takes and what's free:
#
#   hello: RAM to 0x200337f8: code 21,736, constants 34,204, data 104, .bss 155,128; 308,232 bytes free below 0x2007EC00
#
# When the link fails because the RAM is full (.bss reaching 0x2007EC00,
# or past the RAM's 512 KB), it links again to a file of its own with the
# linker told to write it anyway (--noinhibit-exec), and says by how much
# and which variables are the biggest. The plugin's own link is the same
# command with the same output, so the plugin is the same.
objdump=$1 name=$2
shift 2
[ "$1" = -- ] && shift
LIMIT=537390080                         # 0x2007EC00
out= prev=
for a in "$@"; do
    [ "$prev" = -o ] && out=$a
    prev=$a
done
log=$(mktemp "${TMPDIR:-/tmp}/ramfit.XXXXXX")
trap 'rm -f "$log" "$log.elf"' EXIT
"$@" > "$log" 2>&1
status=$?
cat "$log" >&2
# without objdump there's nothing to report: just the link's own result
command -v "$objdump" > /dev/null 2>&1 || exit $status

# what each part of an ELF takes in the SRAM, and where .bss ends
parts() {
    end=$("$objdump" -t "$1" | awk '$NF == "__bss_end__" { print $1; exit }')
    "$objdump" -h -w "$1" | awk -v end="$end" -v name="$name" -v limit="$LIMIT" -v mode="$2" '
        function hex(s,   i, v) {
            s = tolower(s); v = 0
            for (i = 1; i <= length(s); i++) v = v * 16 + index("0123456789abcdef", substr(s, i, 1)) - 1
            return v
        }
        function n(v,   s) {        # 12,345
            s = sprintf("%d", v)
            while (s ~ /[0-9][0-9][0-9][0-9]/) sub(/[0-9][0-9][0-9]($|,)/, ",&", s)
            sub(/^,/, "", s); return s
        }
        $1 ~ /^[0-9]+$/ && /ALLOC/ {
            size = hex($3); vma = hex($4)
            if (vma < 536870912 || vma >= 537395200) { if ($2 == ".text" && size) flash = 1; next }
            if ($2 == ".text") code += size
            else if ($2 == ".data" || $2 == ".tdata") data += size
            else if ($2 == ".bss" || $2 == ".tbss") bss += size
            else constants += size
        }
        END {
            e = hex(end)
            if (flash)
                what = "code in flash (XIP); in RAM: vectors and constants " n(constants) ", data and time-critical code " n(data) ", .bss " n(bss)
            else
                what = "code " n(code) ", constants " n(constants) ", data " n(data) ", .bss " n(bss)
            if (mode == "over")
                printf "%s: RAM overflows: .bss ends at 0x%s, %s bytes past 0x2007EC00 (%s)\n", name, end, n(e - limit), what
            else
                printf "%s: RAM to 0x%s: %s; %s bytes free below 0x2007EC00\n", name, end, what, n(limit - e)
        }'
}

if [ $status = 0 ]; then
    [ -n "$out" ] && [ -f "$out" ] && parts "$out" fit
    exit 0
fi
# too big for the RAM: the same link to a file of its own, written anyway,
# to see by how much
if grep -qE "0x2007EC00|region .RAM. overflowed|will not fit in region .RAM." "$log" && [ -n "$out" ]; then
    skip=0
    for a do
        shift
        if [ $skip = 1 ]; then skip=0; set -- "$@" "$log.elf" -Wl,--noinhibit-exec; continue; fi
        [ "$a" = -o ] && skip=1
        set -- "$@" "$a"
    done
    if "$@" > /dev/null 2>&1 && [ -f "$log.elf" ]; then
        parts "$log.elf" over
        echo "$name: the biggest in RAM:"
        "$objdump" -t "$log.elf" | awk '$4 ~ /^\.(bss|data|text|rodata|tbss|tdata)/ && $1 >= "20000000" && $1 < "20080000" { print $5, $NF }' |
            sort -r | head -8 | awk '{ v = 0; s = tolower($1); for (i = 1; i <= length(s); i++) v = v * 16 + index("0123456789abcdef", substr(s, i, 1)) - 1; printf "  %8d  %s\n", v, $2 }'
    fi
fi
exit $status
