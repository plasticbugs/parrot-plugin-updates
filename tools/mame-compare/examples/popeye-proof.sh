#!/bin/sh
# popeye-proof.sh -- the video parts and the rebuilt image on a real driver
# (README.md "How it was proven"): MAME's Popeye keeps its background in
# the driver's m_background_ram, not in a memory share, and its scroll and
# palette bank in members too.
#
# 1. mame-dump.sh with examples/popeye.desc: the items, the pens, and the
#    background's writes, logged and rebuilt as they come.
# 2. The rebuilt part against compare.py's --rebuild of the log, and
#    against m_background_ram itself, every frame: $C000-$CFFF are the
#    low nibbles and $D000-$DFFF the high ones (popeye_v.cpp,
#    tpp2_state::background_w), so a byte of the item is the low nibble
#    of the image's byte at i and the low nibble of the one at $1000 + i.
# 3. The pens are one set for each palette bank the item shows.
#
# PP_ROMS is the popeye.zip. Everything goes under MC_WORK (default
# $TMPDIR/mame-compare-popeye). MAME runs headless (mame-dump.sh passes
# the full set of flags and a time limit).
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
: "${PP_ROMS:?PP_ROMS is the popeye.zip}"
work=${MC_WORK:-${TMPDIR:-/tmp}/mame-compare-popeye}
frames=${1:-3600}
mkdir -p "$work"

echo "== 1. mame-dump.sh examples/popeye.desc, $frames frames"
"$here/mame-dump.sh" "$here/examples/popeye.desc" "$work/out" -roms "$PP_ROMS" -frames "$frames"

echo "== 2, 3. the rebuilt image, the item and the pens"
python3 -I - "$here" "$here/examples/popeye.desc" "$work/out" <<'PY'
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[1])
import compare
d = compare.parse_desc(sys.argv[2])
rec = 8 + sum(p['size'] for p in d['parts'])
dump = compare.frames(sys.argv[3] + '/mame.dump', d['magic'].encode(), rec)
at, o = {}, 0
for p in d['parts']:
    at[p['name']] = (o, p['size'])
    o += p['size']


def part(f, name):
    a, n = at[name]
    return dump[f][a:a + n]


log = compare.taps(sys.argv[3] + '/mame.taps')
img = compare.rebuild(log, 'bg', 0xC000, 0xDFFF, 0, max(dump))
same_log = sum(part(f, 'background writes') == img[f] for f in dump)
same_ram = 0
for f in dump:
    w, ram = part(f, 'background writes'), part(f, 'background RAM')
    same_ram += ram == bytes((w[i] & 15) | (w[0x1000 + i] & 15) << 4 for i in range(4096))
pens = {}
for f in dump:
    pens.setdefault(part(f, 'palette bank')[0], set()).add(part(f, 'pens'))
print('frames %d, background writes %d' % (len(dump), sum(1 for x in log if x[0] == 'bg')))
print('rebuilt part = --rebuild of the log:      %d/%d frames' % (same_log, len(dump)))
print('rebuilt part gives m_background_ram:      %d/%d frames' % (same_ram, len(dump)))
print('palette banks %s, pen sets for each: %s' % (sorted(pens), [len(pens[k]) for k in sorted(pens)]))
print('background scrolls seen: %d' % len({part(f, 'background scroll') for f in dump}))
ok = same_log == len(dump) and same_ram == len(dump) and all(len(v) == 1 for v in pens.values())
sys.exit(0 if ok else 1)
PY
echo "popeye-proof.sh: passed"
