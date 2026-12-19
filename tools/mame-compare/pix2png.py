#!/usr/bin/env python3
"""pix2png.py FILE.pix OUTDIR [--rot 0|90|180|270] [--prefix P] -- each picture in a
.pix file (a u32 frame, u16 width and height, then B G R A a pixel, as
dump.lua and mame_compare.h write them) as OUTDIR/Pnnnnn.png.

The pictures are turned as MAME shows the game. screen:pixels() is the
screen's own bitmap, before MAME turns it, and FILE.rot beside FILE.pix says
how MAME turns it ("rot 180": dump.lua writes mame.rot, and a model can
write its own with mc_pix_rot()). --rot turns them by that instead, 90 for a
ROT90 driver (clockwise), 270 for ROT270, 0 for the bitmap as it is. With
neither, they aren't turned. tools/png256.py side puts two of them side by
side with their differences marked."""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import png256  # noqa: E402  (tools/png256.py)


def turn(px, w, h, flags):
    """the B G R A pixels as rows of (r, g, b), turned by MAME's orientation
    flags (png256.ROT[90] for a quarter turn clockwise: the turned (x, y) is
    the raw (y, h - 1 - x))"""
    return png256.orient(png256.pix_rows(w, h, px), flags)


def main():
    args = sys.argv[1:]
    rot, prefix, pos = None, '', []
    i = 0
    while i < len(args):
        if args[i] == '--rot':
            rot = int(args[i + 1]) if args[i + 1:] and args[i + 1].isdigit() else -1
            i += 2
        elif args[i] == '--prefix':
            prefix = args[i + 1]
            i += 2
        else:
            pos.append(args[i])
            i += 1
    if len(pos) != 2 or rot not in (None, 0, 90, 180, 270):
        print(__doc__.strip().split('\n')[0], file=sys.stderr)
        sys.exit(2)
    if rot is not None:
        flags, why = png256.ROT[rot], 'by --rot %d' % rot
    else:
        flags = png256.pix_rot(pos[0])
        side = (pos[0][:-4] if pos[0].endswith('.pix') else pos[0]) + '.rot'
        why = 'as %s says' % os.path.basename(side) if flags is not None else None
        flags = flags or 0
    d = open(pos[0], 'rb').read()
    os.makedirs(pos[1], exist_ok=True)
    i, count = 0, 0
    while i + 8 <= len(d):
        n, w, h = struct.unpack_from('<IHH', d, i)
        px = d[i + 8:i + 8 + w * h * 4]
        i += 8 + w * h * 4
        png256.write(os.path.join(pos[1], '%s%05d.png' % (prefix, n)), turn(px, w, h, flags))
        count += 1
    print('pix2png.py: %d pictures in %s' % (count, pos[1]) + (' (turned %s)' % why if why else ''))


if __name__ == '__main__':
    main()
