#!/usr/bin/env python3
"""tapcheck.py DESC DUMP TAPS PART [NAME=OFFSET ...] -- a write log against the dump it came with.

For a tap whose addresses are also in a dumped range (PART, by its name in
the description): each frame's bytes there, with the writes logged in the
next frame applied in the log's order, must be the next frame's bytes. So
no write was missed or misread. NAME=OFFSET moves a tap's addresses into
PART's (snd_sub=0x4000: the sub CPU's $0000 is the main CPU's $4000).
It also checks each tap's times never go back. Between taps on different
CPUs they can: the log is in the order MAME ran the writes, and each CPU
runs its timeslice ahead of the others.

Exit status 1 if a frame doesn't come out, 2 for a bad file.
"""
import os
import sys

sys.dont_write_bytecode = True       # (no __pycache__ beside the scripts)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare  # noqa: E402  (compare.py: the description, the dump, the log)


def main():
    if len(sys.argv) < 5:
        print(__doc__.strip().split('\n')[0], file=sys.stderr)
        sys.exit(2)
    desc = compare.parse_desc(sys.argv[1])
    parts = desc['parts']
    rec = 8 + sum(p['size'] for p in parts)
    dump = compare.frames(sys.argv[2], desc['magic'].encode('latin-1'), rec)
    log = compare.taps(sys.argv[3])
    off, part = 0, None
    for p in parts:
        if p['name'] == sys.argv[4]:
            part = p
            break
        off += p['size']
    if part is None or part['base'] is None or part['kind'] != 'range':
        compare.die('no range part named %s' % sys.argv[4])
    moves = {}
    for x in sys.argv[5:]:
        name, _, v = x.partition('=')
        moves[name] = int(v, 0)
    base, size = part['base'], part['size']
    # the tapped bytes inside the part
    by_frame, touched, last_t, back = {}, set(), {}, 0
    for name, done, addr, data, t in log:
        a = addr + moves.get(name, 0) - base
        if not 0 <= a < size:
            continue
        touched.add(a)
        by_frame.setdefault(done, []).append((a, data))
        if t < last_t.get(name, -1):
            back += 1
        last_t[name] = t
    frames = sorted(dump)
    checked, bad = 0, []
    for k in frames:
        if k + 1 not in dump:
            continue
        now = bytearray(dump[k][off:off + size])
        for a, data in by_frame.get(k, []):
            now[a] = data
        nxt = dump[k + 1][off:off + size]
        wrong = [a for a in touched if now[a] != nxt[a]]
        checked += 1
        if wrong:
            bad.append((k + 1, wrong))
    print('tapcheck: %d writes into %s (%d bytes of it), %d frames checked, %d came out wrong, %d times went back'
          % (sum(len(v) for v in by_frame.values()), part['name'], len(touched), checked, len(bad), back))
    if bad:
        f, wrong = bad[0]
        a = sorted(wrong)[0]
        print('  first: frame %d at %04X' % (f, base + a))
    sys.exit(1 if bad or back else 0)


if __name__ == '__main__':
    main()
