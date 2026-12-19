#!/usr/bin/env python3
"""png256.py -- the kit's PNG chores, with no library to install.

    png256.py crop IN.png OUT.png   the middle 256x192 of a bigger picture (a
                                    MAME snapshot's borders cut off)
    png256.py check FILE.png ...    is each a registry screenshot: a PNG,
                                    exactly 256x192, 100 KB at most
                                    (docs/screenshots.md)
    png256.py same A.png B.png      do two 256x192 pictures show the same
                                    thing, each pixel taken as the nearest of
                                    the console's 15 colours (emulators'
                                    palettes differ a little)

For looking at pictures while you work (not for the registry):

    png256.py halve IN.png OUT.png  half the size each way, each 2x2 block
                                    its most common colour (a MAME snapshot
                                    at 2x back to 1x, colours unchanged)
    png256.py side OUT.png A.png B.png ...
                                    side by side, 8 pixels apart; with two of
                                    the same size, a third shows where they
                                    differ (in magenta, the rest dimmed)
    png256.py sheet OUT.png [--cols N] IN.png ...
                                    a contact sheet: the pictures in a grid,
                                    N to a row (4), in the order given
    png256.py zoom IN OUT.png X Y W H [SCALE]
                                    the part W x H at X,Y, each pixel made
                                    SCALE x SCALE (4), to see a sprite
    png256.py diff A B [--out OUT.png] [--show N]
                                    where two pictures differ, colour for
                                    colour: the pixels and the box around
                                    them. Two .pix files: each frame in both,
                                    N lines at most (20), and OUT.png the
                                    first that differs, side by side. Exits 1
                                    when they differ

Every IN, A and B can be a frame of a .pix file (tools/mame-compare's:
MAME's screen:pixels() from dump.lua, or a model's mc_pix()) as
FILE.pix:FRAME, or FILE.pix for its first. tools/mame-compare/pix2png.py
turns a whole .pix into PNGs.

A .pix holds the screen's bitmap as the board draws it, and a frame of one
is turned as MAME shows the game: by FILE.rot beside it ("rot 180", which
dump.lua writes as mame.rot, and mc_pix_rot() for a model), else by the
first .rot of the command's other .pix files (so a model's pictures beside
MAME's are turned the same), else not at all. --rot N (0, 90, 180 or 270,
clockwise) anywhere in a command turns them all by N instead; --rot 0 for
the bitmaps as they are. A diff's x and y are in the turned pictures.

The console's colours as a C header, for previews a test writes itself:
`lib/tms9918_rgb.h`, the same values as TMS below.

Reads 8-bit RGB, RGBA and palette PNGs that aren't interlaced, which is what
MAME, openMSX and this kit write. Python's standard library is all it needs.
"""
import re
import struct
import sys
import zlib

W, H, MAX_BYTES = 256, 192, 100 * 1024
# the TMS9918A's colours as the SDK draws them (vdp.c's vdp_rgb); 0 and 1 are both black
TMS = [(0, 0, 0), (0, 0, 0), (33, 200, 66), (94, 220, 120), (84, 85, 237), (125, 118, 252), (212, 82, 77),
       (66, 235, 245), (252, 85, 84), (255, 121, 120), (212, 193, 84), (230, 206, 128), (33, 176, 59),
       (201, 91, 186), (204, 204, 204), (255, 255, 255)]


def pix_frames(path):
    """a .pix file's pictures: (frame, width, height, B G R A bytes) each"""
    try:
        d = open(path, "rb").read()
    except OSError as e:
        sys.exit(str(e))
    i = 0
    while i + 8 <= len(d):
        n, w, h = struct.unpack_from("<IHH", d, i)
        if i + 8 + w * h * 4 > len(d):
            sys.exit(f"{path}: frame {n} is cut short")
        yield n, w, h, d[i + 8 : i + 8 + w * h * 4]
        i += 8 + w * h * 4


def pix_rows(w, h, px):
    rows = [[(px[k + 2], px[k + 1], px[k]) for k in range(y * w * 4, (y + 1) * w * 4, 4)] for y in range(h)]
    return orient(rows, ORIENT) if ORIENT else rows


# MAME's orientation flags (emu/emucore.h): the axes swapped first, then
# the picture mirrored; ROT90 is a quarter turn clockwise
FLIP_X, FLIP_Y, SWAP_XY = 1, 2, 4
ROT = {0: 0, 90: SWAP_XY | FLIP_X, 180: FLIP_X | FLIP_Y, 270: SWAP_XY | FLIP_Y}
ORIENT = 0                      # the turn of every .pix frame read (main sets it)


def orient(rows, flags):
    """rows turned and mirrored by MAME's orientation flags"""
    if flags & SWAP_XY:
        rows = [list(r) for r in zip(*rows)]
    if flags & FLIP_X:
        rows = [r[::-1] for r in rows]
    if flags & FLIP_Y:
        rows = rows[::-1]
    return rows


def rot_flags(text):
    """a .rot file's "rot N [flipx] [flipy]" (MAME Lua's screen:orientation():
    the angle clockwise, then a mirror of the turned picture) as flags"""
    w = text.split()
    if len(w) < 2 or w[0] != "rot" or not w[1].isdigit() or int(w[1]) not in ROT or any(x not in ("flipx", "flipy") for x in w[2:]):
        return None
    return ROT[int(w[1])] ^ (FLIP_X if "flipx" in w else 0) ^ (FLIP_Y if "flipy" in w else 0)


def pix_rot(path):
    """the orientation flags in FILE.rot beside FILE.pix, or None when there's none"""
    rot = (path[:-4] if path.endswith(".pix") else path) + ".rot"
    try:
        text = open(rot).read()
    except OSError:
        return None
    flags = rot_flags(text)
    if flags is None:
        sys.exit(f"{rot}: not \"rot 0|90|180|270 [flipx] [flipy]\": {text.strip()!r}")
    return flags


def take_rot(args):
    """args without --rot N, and the turn for their .pix frames: --rot N, else
    the first .pix among them with a .rot beside it, else none"""
    rest, flags = [], None
    while args:
        if args[0] == "--rot" and len(args) > 1:
            if not args[1].isdigit() or int(args[1]) not in ROT:
                sys.exit("--rot is 0, 90, 180 or 270")
            flags, args = ROT[int(args[1])], args[2:]
        else:
            rest, args = rest + [args[0]], args[1:]
    if flags is None:
        for a in rest:
            spec = pix_spec(a)
            if spec and pix_rot(spec[0]) is not None:
                flags = pix_rot(spec[0])
                break
    return rest, flags or 0


def pix_spec(path):
    """FILE.pix or FILE.pix:FRAME -> (FILE.pix, FRAME or None); None when it isn't one"""
    m = re.fullmatch(r"(.*\.pix)(?::(\d+))?", path)
    return (m.group(1), int(m.group(2)) if m.group(2) else None) if m else None


def read(path):
    """-> width, height, rows of (r, g, b); a PNG, or a frame of a .pix file"""
    spec = pix_spec(path)
    if spec:
        for n, w, h, px in pix_frames(spec[0]):
            if spec[1] is None or n == spec[1]:
                rows = pix_rows(w, h, px)
                return len(rows[0]) if rows else 0, len(rows), rows
        sys.exit(f"{spec[0]}: no frame {spec[1]}" if spec[1] is not None else f"{spec[0]}: no pictures")
    d = open(path, "rb").read()
    if d[:8] != b"\x89PNG\r\n\x1a\n":
        sys.exit(f"{path}: not a PNG")
    p, idat, plte = 8, b"", None
    while p < len(d):
        n, kind = struct.unpack_from(">I4s", d, p)
        body = d[p + 8 : p + 8 + n]
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, lace = struct.unpack(">IIBBBBB", body)
        elif kind == b"PLTE":
            plte = [tuple(body[i : i + 3]) for i in range(0, n, 3)]
        elif kind == b"IDAT":
            idat += body
        p += 12 + n
    if depth != 8 or ctype not in (2, 3, 6) or lace:
        sys.exit(f"{path}: an 8-bit RGB, RGBA or palette PNG without interlace is wanted")
    bpp = {2: 3, 3: 1, 6: 4}[ctype]
    raw, stride = zlib.decompress(idat), w * bpp
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        if ctype == 3:
            rows.append([plte[v] for v in line])
        else:
            rows.append([tuple(line[i : i + 3]) for i in range(0, stride, bpp)])
    return w, h, rows


def write(path, rows):
    """a palette PNG when the picture has 256 colours or fewer (the console's always has)"""
    h, w = len(rows), len(rows[0])
    colours = sorted({px for r in rows for px in r})

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    if len(colours) <= 256:
        index = {c: i for i, c in enumerate(colours)}
        raw = b"".join(b"\0" + bytes(index[px] for px in r) for r in rows)
        body = chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 3, 0, 0, 0)) + chunk(b"PLTE", bytes(v for c in colours for v in c))
    else:
        raw = b"".join(b"\0" + bytes(v for px in r for v in px) for r in rows)
        body = chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + body + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def blank(w, h, c=(48, 48, 48)):
    return [[c] * w for _ in range(h)]


def paste(dst, rows, x0, y0):
    for y, r in enumerate(rows):
        dst[y0 + y][x0:x0 + len(r)] = r


def halve(rows):
    out = []
    for y in range(0, len(rows) - 1, 2):
        a, b = rows[y], rows[y + 1]
        line = []
        for x in range(0, len(a) - 1, 2):
            px = [a[x], a[x + 1], b[x], b[x + 1]]
            line.append(max(px, key=px.count))        # ties: the first, top left
        out.append(line)
    return out


def differ(a, b):
    memo = {}
    near = lambda px: memo.setdefault(px, nearest(px))
    return [[(255, 0, 255) if near(pa) != near(pb) else tuple(v // 3 for v in pa) for pa, pb in zip(ra, rb)]
            for ra, rb in zip(a, b)]


def box(a, b):
    """the pixels that differ, colour for colour: (count, x0, x1, y0, y1)"""
    n, x0, x1, y0, y1 = 0, None, None, None, None
    for y, (ra, rb) in enumerate(zip(a, b)):
        if ra == rb:
            continue
        for x, (pa, pb) in enumerate(zip(ra, rb)):
            if pa != pb:
                n += 1
                x0 = x if x0 is None else min(x0, x)
                x1 = x if x1 is None else max(x1, x)
                y0 = y if y0 is None else y0
                y1 = y
    return n, x0, x1, y0, y1


def exact_differ(a, b):
    return [[(255, 0, 255) if pa != pb else tuple(v // 3 for v in pa) for pa, pb in zip(ra, rb)] for ra, rb in zip(a, b)]


def side_by_side(panels):
    gap = 8
    out = blank(sum(len(r[0]) for r in panels) + gap * (len(panels) + 1), max(len(r) for r in panels) + 2 * gap)
    x = gap
    for r in panels:
        paste(out, r, x, gap)
        x += len(r[0]) + gap
    return out


def diff_cmd(args):
    out, show, pos = None, 20, []
    while args:
        if args[0] in ("--out", "--show") and len(args) > 1:
            out, show = (args[1], show) if args[0] == "--out" else (out, int(args[1]))
            args = args[2:]
        else:
            pos, args = pos + [args[0]], args[1:]
    if len(pos) != 2:
        sys.exit(__doc__)
    sa, sb = pix_spec(pos[0]), pix_spec(pos[1])
    whole = bool(sa and sb and sa[1] is None and sb[1] is None)
    if whole:                                           # two .pix files: frame by frame
        b = {n: (w, h, px) for n, w, h, px in pix_frames(sb[0])}
        pairs = (((n, w, h, px), b[n]) for n, w, h, px in pix_frames(sa[0]) if n in b)
    else:
        (wa, ha, ra), (wb, hb, rb) = read(pos[0]), read(pos[1])
        pairs = [((None, wa, ha, ra), (wb, hb, rb))]
    both = same = shown = 0
    first, found, wrote = None, False, False
    for (n, w, h, pa), (wb, hb, pb) in pairs:
        both += 1
        name = f"frame {n}: " if n is not None else ""
        if (w, h) != (wb, hb):
            if n is not None and ORIENT & SWAP_XY:          # (the sizes as the pictures are shown)
                w, h, wb, hb = h, w, hb, wb
            line = f"{name}{w}x{h} against {wb}x{hb}"
        else:
            if n is not None and pa == pb:
                same += 1
                continue
            ra, rb = (pix_rows(w, h, pa), pix_rows(wb, hb, pb)) if n is not None else (pa, pb)
            if n is not None:
                w, h = len(ra[0]) if ra else 0, len(ra)
            k, x0, x1, y0, y1 = box(ra, rb)
            if not k:
                same += 1
                continue
            line = f"{name}{k} pixel{' differs' if k == 1 else 's differ'}, x {x0}-{x1}, y {y0}-{y1}"
            if out and not wrote:
                write(out, side_by_side([ra, rb, exact_differ(ra, rb)]))
                wrote = True
        if not found:
            found, first = True, n
        if shown < show:
            print(line)
        shown += 1
    if shown > show:
        print(f"... and {shown - show} more")
    if both == 0:
        sys.exit(f"{pos[0]} and {pos[1]}: no frame in both")
    if whole:
        print(f"{same} of {both} frames the same" + (f", the first difference at frame {first}" if first is not None else ""))
    elif not shown:
        print(f"the same picture, colour for colour ({w}x{h})")
    if wrote:
        print(f"{out}: A, B, and where they differ (magenta)")
    sys.exit(1 if shown else 0)


def nearest(px):
    return min(range(1, 16), key=lambda i: sum((a - b) ** 2 for a, b in zip(px, TMS[i])))


def main():
    global ORIENT
    cmd, args = (sys.argv[1] if len(sys.argv) > 1 else ""), sys.argv[2:]
    args, ORIENT = take_rot(args)
    if cmd == "crop" and len(args) == 2:
        w, h, rows = read(args[0])
        if w < W or h < H:
            sys.exit(f"{args[0]}: {w}x{h} is smaller than {W}x{H}")
        x, y = (w - W) // 2, (h - H) // 2
        write(args[1], [r[x : x + W] for r in rows[y : y + H]])
        print(f"{args[1]}: {W}x{H} from the middle of {w}x{h}")
    elif cmd == "check" and args:
        bad = 0
        for path in args:
            w, h, _ = read(path)
            size = len(open(path, "rb").read())
            why = []
            if (w, h) != (W, H):
                why.append(f"it is {w}x{h}, not {W}x{H}")
            if size > MAX_BYTES:
                why.append(f"it is {size} bytes, more than {MAX_BYTES}")
            print(f"{path}: {'ok' if not why else '; '.join(why)} ({size} bytes)")
            bad += bool(why)
        sys.exit(1 if bad else 0)
    elif cmd == "same" and len(args) == 2:
        (wa, ha, a), (wb, hb, b) = read(args[0]), read(args[1])
        if (wa, ha) != (wb, hb):
            sys.exit(f"{wa}x{ha} against {wb}x{hb}")
        memo = {}
        diff = [(x, y) for y in range(ha) for x in range(wa)
                if memo.setdefault(a[y][x], nearest(a[y][x])) != memo.setdefault(b[y][x], nearest(b[y][x]))]
        if diff:
            x, y = diff[0]
            sys.exit(f"{len(diff)} pixels differ, the first at {x},{y}: {a[y][x]} against {b[y][x]}")
        print(f"the same picture ({wa}x{ha})")
    elif cmd == "halve" and len(args) == 2:
        w, h, rows = read(args[0])
        write(args[1], halve(rows))
        print(f"{args[1]}: {w // 2}x{h // 2} from {w}x{h}")
    elif cmd == "side" and len(args) >= 3:
        pics = [read(p) for p in args[1:]]
        panels = [r for _, _, r in pics]
        if len(pics) == 2 and pics[0][:2] == pics[1][:2]:
            panels.append(differ(panels[0], panels[1]))
        write(args[0], side_by_side(panels))
        print(f"{args[0]}: {len(panels)} side by side" + (" (the third: where they differ)" if len(panels) == 3 and len(pics) == 2 else ""))
    elif cmd == "sheet" and len(args) >= 2:
        out_path, rest, cols = args[0], args[1:], 4
        if rest[:1] == ["--cols"]:
            cols, rest = int(rest[1]), rest[2:]
        if not rest:
            sys.exit(__doc__)
        pics = [read(p)[2] for p in rest]
        cw, ch, gap = max(len(r[0]) for r in pics), max(len(r) for r in pics), 4
        n_rows = (len(pics) + cols - 1) // cols
        out = blank(gap + min(cols, len(pics)) * (cw + gap), gap + n_rows * (ch + gap))
        for i, r in enumerate(pics):
            paste(out, r, gap + (i % cols) * (cw + gap), gap + (i // cols) * (ch + gap))
        write(out_path, out)
        print(f"{out_path}: {len(pics)} pictures, {cols} to a row")
    elif cmd == "zoom" and len(args) in (6, 7):
        w, h, rows = read(args[0])
        x0, y0, cw, ch = (int(v) for v in args[2:6])
        scale = int(args[6]) if len(args) == 7 else 4
        if cw < 1 or ch < 1 or scale < 1 or x0 < 0 or y0 < 0 or x0 + cw > w or y0 + ch > h:
            sys.exit(f"{args[0]}: {cw}x{ch} at {x0},{y0} isn't inside {w}x{h}")
        out = []
        for r in rows[y0 : y0 + ch]:
            line = [px for px in r[x0 : x0 + cw] for _ in range(scale)]
            out += [line] * scale
        write(args[1], out)
        print(f"{args[1]}: {cw}x{ch} at {x0},{y0}, {scale} times the size")
    elif cmd == "diff":
        diff_cmd(args)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
