#!/usr/bin/env python3
"""compare.py DESC A.dump B.dump [A.pix B.pix] [options] -- two runs' frames side by side.

A and B are usually MAME's (mame-dump.sh) and the model's (mame_compare.h),
with the record the description gives (README.md). For each part it prints
how many frames match and the first frame and place where it differs.

MAME can stop a CPU in the middle of an instruction at a frame's end, so
one or two bytes that differ for one frame are counted but don't fail. A
range, share, item or rebuilt part fails when more than two of its bytes
(entries, for an item) differ in a frame, or when one still differs a frame
later; a palette the same, by pens. Registers are shown but never fail
(MAME's PC can be inside an instruction). Any picture difference fails.

  --taps A.taps B.taps  the two write logs too: the same writes in the same
                        order, each at the same machine time (--slack-us)
  --rebuild TAP FIRST LAST [--fill X]
                        rebuild an image of FIRST..LAST from each log's
                        writes by TAP (the last byte written to each
                        address, X before any: default 0) and compare them
                        frame by frame as a part (needs --taps; more than
                        one --rebuild is fine)
  --slack-us X          how far a write's time may be off, in microseconds
                        (default 0: exactly)
  --strict              any difference fails, registers too
  --from N              compare from frame N on
  --show N              list up to N differing frames for each part

Exit status 1 if anything fails, 2 for a bad description or file.
"""
import re
import struct
import sys


def die(msg):
    print('compare.py: ' + msg, file=sys.stderr)
    sys.exit(2)


def parse_desc(name):
    """The description, as dump.lua reads it: the magic and the parts in record order."""
    d = {'magic': 'MCFR', 'parts': [], 'taps': [], 'system': None}
    for lineno, line in enumerate(open(name), 1):
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        m = re.match(r'(\S+)\s*(.*)$', line)
        word, rest = m.group(1), m.group(2)
        pname = None
        if rest.startswith('"'):
            m = re.match(r'"([^"]*)"\s*(.*)$', rest)
            if not m:
                die('%s:%d: a name\'s closing quote' % (name, lineno))
            pname, rest = m.group(1), m.group(2)
        a = rest.split()
        at = '%s:%d' % (name, lineno)

        def num(s):
            try:
                return int(s, 0)
            except (TypeError, ValueError):
                die('%s: not a whole number: %s' % (at, s))
        if word == 'system':
            d['system'] = a[0]
        elif word == 'magic':
            if len(a) != 1 or len(a[0]) != 4:
                die(at + ': the magic is 4 characters')
            d['magic'] = a[0]
        elif word in ('screen', 'frames', 'pixevery', 'fps', 'frames_by_time', 'input'):
            pass
        elif word in ('range', 'share'):
            if word == 'range':
                if len(a) < 4:
                    die(at + ': range "name" CPU SPACE FIRST LAST')
                first, last = num(a[2]), num(a[3])
            else:
                if len(a) < 3:
                    die(at + ': share "name" TAG FIRST LAST')
                first, last = num(a[1]), num(a[2])
            if last < first:
                die(at + ': last before first')
            d['parts'].append({'kind': word, 'name': pname or '%s %s' % (word, a[0]), 'size': last - first + 1,
                               'base': first})
        elif word == 'regs':
            regs = []
            for r in a[1:]:
                m = re.match(r'([^:]+):([124])$', r)
                if not m:
                    die('%s: a register is NAME:1, NAME:2 or NAME:4, not %s' % (at, r))
                regs.append((m.group(1), int(m.group(2))))
            d['parts'].append({'kind': 'regs', 'name': pname or 'regs ' + a[0], 'size': sum(n for _, n in regs),
                               'base': None, 'regs': regs})
        elif word == 'tap':
            if len(a) < 5:
                die(at + ': tap NAME CPU SPACE FIRST LAST')
            d['taps'].append(a[0])
        elif word == 'item':
            if len(a) < 4:
                die(at + ': item "name" TAG ITEM FIRST LAST [BYTES]')
            first, last = num(a[2]), num(a[3])
            nb = num(a[4]) if len(a) > 4 else 1
            if nb not in (1, 2, 4, 8):
                die(at + ': an entry is 1, 2, 4 or 8 bytes')
            if last < first:
                die(at + ': last before first')
            d['parts'].append({'kind': 'item', 'name': pname or 'item ' + a[1], 'size': (last - first + 1) * nb,
                               'base': first, 'unit': nb})
        elif word == 'palette':
            if len(a) < 3 or (len(a) > 3 and a[3] != 'indirect'):
                die(at + ': palette "name" TAG FIRST LAST [indirect]')
            first, last = num(a[1]), num(a[2])
            if last < first:
                die(at + ': last before first')
            d['parts'].append({'kind': 'palette', 'name': pname or 'palette ' + a[0], 'size': 3 * (last - first + 1),
                               'base': first, 'unit': 3})
        elif word == 'rebuilt':
            if len(a) < 3:
                die(at + ': rebuilt "name" TAP FIRST LAST [FILL]')
            first, last = num(a[1]), num(a[2])
            if last < first:
                die(at + ': last before first')
            d['parts'].append({'kind': 'rebuilt', 'name': pname or 'rebuilt ' + a[0], 'size': last - first + 1,
                               'base': first, 'tap': a[0], 'fill': num(a[3]) if len(a) > 3 else 0})
        else:
            die('%s: what is %s?' % (at, word))
    return d


def frames(name, magic, rec):
    try:
        d = open(name, 'rb').read()
    except OSError as e:
        die(str(e))
    if len(d) % rec:
        print('compare.py: %s: %d bytes, not whole records of %d (the description and the dump differ?)'
              % (name, len(d), rec), file=sys.stderr)
    out = {}
    for i in range(0, len(d) - rec + 1, rec):
        if d[i:i + 4] != magic:
            die('%s: bad record at %d (%r, not %r)' % (name, i, d[i:i + 4], magic))
        out[int.from_bytes(d[i + 4:i + 8], 'little')] = d[i + 8:i + rec]
    return out


def pix(name):
    try:
        d = open(name, 'rb').read()
    except OSError as e:
        die(str(e))
    i, out = 0, {}
    while i + 8 <= len(d):
        n, w, h = struct.unpack_from('<IHH', d, i)
        out[n] = (w, h, d[i + 8:i + 8 + w * h * 4])
        i += 8 + w * h * 4
    return out


def reg_at(part, j):
    k = 0
    for r, n in part['regs']:
        if j < k + n:
            return r
        k += n
    return '?'


def taps(name):
    try:
        lines = open(name).read().split('\n')
    except OSError as e:
        die(str(e))
    out = []
    for ln, line in enumerate(lines, 1):
        f = line.split()
        if not f:
            continue
        if len(f) != 6:
            die('%s:%d: a tap line is NAME FRAME ADDRESS DATA SECONDS ATTOSECONDS' % (name, ln))
        out.append((f[0], int(f[1]), int(f[2], 16), int(f[3], 16), int(f[4]) * 10 ** 18 + int(f[5])))
    return out


def rebuild(log, tap, first, last, fill, upto):
    """Frames 1..upto of an image of first..last made from a write log's writes
    by tap: at frame k, the last byte written to each address in the frames
    before k ended (the log's FRAME is the frames done before the write), as
    dump.lua's rebuilt parts and mame_compare.h's mc_written_t keep it."""
    img = bytearray([fill & 0xFF]) * (last - first + 1)
    by_frame = {}
    for name, done, addr, data, _ in log:
        if name == tap and first <= addr <= last:
            by_frame.setdefault(done, []).append((addr - first, data))
    out = {}
    for k in range(1, upto + 1):
        for a, v in by_frame.get(k - 1, []):
            img[a] = v
        out[k] = bytes(img)
    return out


def compare_taps(a_name, b_name, slack_as, from_frame):
    a = [t for t in taps(a_name) if t[1] + 1 >= from_frame]
    b = [t for t in taps(b_name) if t[1] + 1 >= from_frame]
    n = min(len(a), len(b))
    # the same write is its tap, address and data: a write logged in the
    # next frame by one side (it fell on the other side of a frame's end)
    # is the same write, and its time says how far apart the two were
    k = next((i for i in range(n) if (a[i][0], a[i][2], a[i][3]) != (b[i][0], b[i][2], b[i][3])), None)
    bad = 0
    line = '  %-20s %d vs %d writes' % ('writes', len(a), len(b))
    if k is not None:
        x, y = a[k], b[k]
        line += ', write %d differs: %s frame %d %04X=%02X vs %s frame %d %04X=%02X' % (
            k + 1, x[0], x[1], x[2], x[3], y[0], y[1], y[2], y[3])
        bad = 1
    elif len(a) != len(b):
        line += ', the same as far as the shorter goes'
        bad = 1
    else:
        line += ', the same writes in the same order'
    print(line)
    upto = k if k is not None else n
    edge = [i for i in range(upto) if a[i][1] != b[i][1]]
    if edge:
        i = edge[0]
        print('  %-20s %d logged a frame apart (first: write %d, %s %04X, frame %d vs %d): judged by their times'
              % ('frame edges', len(edge), i + 1, a[i][0], a[i][2], a[i][1], b[i][1]))
    off = [(abs(a[i][4] - b[i][4]), i) for i in range(upto) if a[i][4] != b[i][4]]
    if off:
        worst, wi = max(off)
        first = off[0][1]
        print('  %-20s %d/%d at the same time; first off: write %d (%s frame %d %04X) by %.3f us; most: %.3f us'
              % ('write times', upto - len(off), upto, first + 1, a[first][0], a[first][1], a[first][2],
                 abs(a[first][4] - b[first][4]) / 1e12, worst / 1e12))
        if worst > slack_as:
            bad = 1
    else:
        print('  %-20s %d/%d at the same time' % ('write times', upto, upto))
    return bad


def main():
    args = sys.argv[1:]
    opts = {'taps': None, 'slack': 0.0, 'strict': False, 'from': 0, 'show': 0, 'rebuild': []}
    pos = []
    i = 0
    while i < len(args):
        x = args[i]
        if x == '--taps':
            opts['taps'] = args[i + 1:i + 3]
            if len(opts['taps']) != 2:
                die('--taps A.taps B.taps')
            i += 3
        elif x == '--slack-us':
            opts['slack'] = float(args[i + 1])
            i += 2
        elif x == '--rebuild':
            r = args[i + 1:i + 4]
            if len(r) != 3:
                die('--rebuild TAP FIRST LAST [--fill X]')
            try:
                first, last = int(r[1], 0), int(r[2], 0)
            except ValueError:
                die('--rebuild TAP FIRST LAST: not whole numbers: %s %s' % (r[1], r[2]))
            if last < first:
                die('--rebuild: last before first')
            i += 4
            fill = 0
            if i < len(args) and args[i] == '--fill':
                fill = int(args[i + 1], 0)
                i += 2
            opts['rebuild'].append((r[0], first, last, fill))
        elif x == '--strict':
            opts['strict'] = True
            i += 1
        elif x == '--from':
            opts['from'] = int(args[i + 1])
            i += 2
        elif x == '--show':
            opts['show'] = int(args[i + 1])
            i += 2
        elif x.startswith('--'):
            die('what is %s?' % x)
        else:
            pos.append(x)
            i += 1
    if len(pos) not in (3, 5):
        print(__doc__.strip().split('\n')[0], file=sys.stderr)
        sys.exit(2)
    desc = parse_desc(pos[0])
    parts = desc['parts']
    rec = 8 + sum(p['size'] for p in parts)
    magic = desc['magic'].encode('latin-1')
    a, b = frames(pos[1], magic, rec), frames(pos[2], magic, rec)
    if opts['rebuild']:
        # each rebuilt image is one more part, after the record's own
        if not opts['taps']:
            die('--rebuild needs --taps A.taps B.taps')
        la, lb = taps(opts['taps'][0]), taps(opts['taps'][1])
        upto = max(max(a, default=0), max(b, default=0))
        for tap, first, last, fill in opts['rebuild']:
            ra, rb = rebuild(la, tap, first, last, fill, upto), rebuild(lb, tap, first, last, fill, upto)
            for f in a:
                a[f] += ra[f]
            for f in b:
                b[f] += rb[f]
            parts = parts + [{'kind': 'rebuilt', 'name': '%s writes' % tap, 'size': last - first + 1, 'base': first}]
    common = sorted(f for f in set(a) & set(b) if f >= opts['from'])
    if not common:
        print('no frames in common')
        sys.exit(1)
    print('frames compared: %d (%d..%d)' % (len(common), common[0], common[-1]))
    bad = 0
    off = 0
    for p in parts:
        n, base = p['size'], p['base']
        unit = p.get('unit', 1)            # bytes an entry: an item's size, a pen's 3
        diff = [f for f in common if a[f][off:off + n] != b[f][off:off + n]]

        def units_of(f):
            x, y = a[f][off:off + n], b[f][off:off + n]
            return {k // unit for k in range(n) if x[k] != y[k]}

        def show(f, u):
            """unit u of frame f: where it is and its two values"""
            x, y = a[f][off + u * unit:off + (u + 1) * unit], b[f][off + u * unit:off + (u + 1) * unit]
            if p['kind'] == 'palette':
                return 'pen %d' % (base + u), x.hex().upper(), y.hex().upper()
            if p['kind'] == 'item':
                return 'entry %d' % (base + u), x[::-1].hex().upper(), y[::-1].hex().upper()
            if base is None:
                return 'byte %d' % u, '%02X' % x[0], '%02X' % y[0]
            return '%04X' % (base + u), '%02X' % x[0], '%02X' % y[0]

        # a real difference: more than two bytes (entries, pens) in a frame,
        # or one that still differs a frame later (an instruction MAME
        # stopped in the middle of leaves one or two bytes of one frame)
        lasting = [f for f in diff if len(units_of(f)) > 2 or
                   (f + 1 in a and f + 1 in b and units_of(f) & units_of(f + 1))]
        line = '  %-20s %d/%d frames identical' % (p['name'], len(common) - len(diff), len(common))
        if diff:
            f = (lasting or diff)[0]
            j = min(units_of(f))
            where, vx, vy = show(f, j)
            line += ', first%s difference frame %d at %s (%s vs %s)' % (' lasting' if lasting else '', f, where, vx, vy)
            if base is None:
                line += ' [%s]' % reg_at(p, j)
            if opts['strict'] or (base is not None and lasting):
                bad = 1
        print(line)
        for f in diff[:opts['show']]:
            ks = sorted(units_of(f))
            items = []
            for k in ks[:8]:
                where, vx, vy = show(f, k)
                items.append((reg_at(p, k) if base is None else where) + ' %s/%s' % (vx, vy))
            print('      frame %d: %s' % (f, ' '.join(items)) + (' ...' if len(ks) > 8 else ''))
        off += n
    if len(pos) == 5:
        pa, pb = pix(pos[3]), pix(pos[4])
        both = sorted(f for f in set(pa) & set(pb) if f >= opts['from'])
        same, first = 0, None
        for f in both:
            if pa[f] == pb[f]:
                same += 1
            elif first is None:
                w, h, x = pa[f]
                y = pb[f][2]
                if (w, h) != pb[f][:2]:
                    first = '%d: sizes %dx%d vs %dx%d' % (f, w, h, pb[f][0], pb[f][1])
                else:
                    k = next((i for i in range(0, len(x), 4) if x[i:i + 3] != y[i:i + 3]), None)
                    if k is None:
                        first = '%d: only the unused fourth bytes' % f
                    else:
                        first = '%d at %d,%d (%s vs %s)' % (f, (k // 4) % w, (k // 4) // w, x[k:k + 3].hex(), y[k:k + 3].hex())
        print('  %-20s %d/%d identical%s' % ('picture', same, len(both), ', first difference ' + first if first else ''))
        if first:
            bad = 1
    if opts['taps']:
        bad |= compare_taps(opts['taps'][0], opts['taps'][1], opts['slack'] * 1e12, opts['from'])
    sys.exit(bad)


if __name__ == '__main__':
    main()
