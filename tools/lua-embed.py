#!/usr/bin/env python3
"""lua-embed.py OUT.h BASE_DIR MAIN.lua [FILE ...]

A Lua app's files as a C header, for the Lua runtime to build into the
plugin (lua/main.c includes it). cmake/parrotcart.cmake's parrotcart_lua()
runs this. Each file is known by its path under BASE_DIR, with forward
slashes, and the first one is the script the plugin starts.

The plugin's image is copied into the chip's RAM, and the RAM the image
doesn't take is Lua's fast heap. So the .lua files are stored deflated
(raw deflate, RFC 1951) when that saves more than the inflater costs, and
the runtime inflates a script into Lua's heap when it loads it (lua/main.c,
rt_push_builtin()). Other files stay as they are, so file.read() can take a
part of one without inflating all of it.

The deflate is written here in Python alone, so the header and the plugin
are the same bytes on every computer: zlib's output depends on its
version and how it was built. zlib only checks the result.
"""
import os
import sys
import zlib

# what the inflater adds to a plugin (swzip_inflate() and its tables, from
# an ARM build): when deflating saves less than this, it isn't done
INFLATER_COST = 3072

# ---- raw deflate ---------------------------------------------------------------------
LEN_BASE = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131,
            163, 195, 227, 258]
LEN_EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0]
DIST_BASE = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049,
             3073, 4097, 6145, 8193, 12289, 16385, 24577]
DIST_EXTRA = [0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13]
CL_ORDER = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15]
WINDOW, MIN_MATCH, MAX_MATCH, MAX_CHAIN = 32768, 3, 258, 256

LEN_CODE = [0] * (MAX_MATCH + 1)            # a match's length: the index of its code
for c in range(len(LEN_BASE) - 1):
    for n in range(LEN_BASE[c], LEN_BASE[c + 1]):
        LEN_CODE[n] = c
LEN_CODE[MAX_MATCH] = len(LEN_BASE) - 1


def dist_code(d):
    c = 0
    while c + 1 < len(DIST_BASE) and DIST_BASE[c + 1] <= d:
        c += 1
    return c


def matches(data):
    """LZ77 with hash chains and a byte of lazy matching: a list of
    literals (0-255) and (length, distance) pairs"""
    n = len(data)
    head, prev = {}, [-1] * n
    out = []

    def insert(i):
        if i + MIN_MATCH <= n:
            key = data[i:i + MIN_MATCH]
            prev[i] = head.get(key, -1)
            head[key] = i

    def longest(i):
        if i + MIN_MATCH > n:
            return 0, 0
        limit = min(MAX_MATCH, n - i)
        best, dist = 0, 0
        j, chain = head.get(data[i:i + MIN_MATCH], -1), MAX_CHAIN
        while j >= 0 and i - j <= WINDOW and chain:
            if best < limit and data[j + best] == data[i + best]:
                k = 0
                while k + 16 <= limit and data[j + k:j + k + 16] == data[i + k:i + k + 16]:
                    k += 16
                while k < limit and data[j + k] == data[i + k]:
                    k += 1
                if k > best:
                    best, dist = k, i - j
                    if k == limit:
                        break
            j, chain = prev[j], chain - 1
        return (best, dist) if best >= MIN_MATCH else (0, 0)

    i = 0
    pending = None                              # a match at i - 1, waiting to see i's
    while i < n:
        here = longest(i)
        insert(i)
        if pending:
            if here[0] > pending[0]:            # longer from here: the byte before goes as it is
                out.append(data[i - 1])
                pending = here
                i += 1
                continue
            length, dist = pending
            out.append((length, dist))
            for k in range(i + 1, i - 1 + length):
                insert(k)
            i += length - 1
            pending = None
            continue
        if here[0]:
            pending = here
        else:
            out.append(data[i])
        i += 1
    if pending:
        out.append(pending)
    return out


def code_lengths(freq, limit):
    """Huffman code lengths for these counts, none longer than limit (the
    counts are halved and the code built again until it fits). At least two
    symbols get a code, so every code is complete."""
    freq = list(freq)
    used = [s for s, f in enumerate(freq) if f]
    for s in range(len(freq)):
        if len(used) >= 2:
            break
        if s not in used:
            freq[s] = 1
            used.append(s)
    while True:
        nodes = sorted((freq[s], s, [s]) for s in used)
        lengths = [0] * len(freq)
        while len(nodes) > 1:
            a, b = nodes[0], nodes[1]
            for s in a[2] + b[2]:
                lengths[s] += 1
            nodes = sorted(nodes[2:] + [(a[0] + b[0], min(a[1], b[1]), a[2] + b[2])])
        if max(lengths) <= limit:
            return lengths
        freq = [max(1, f // 2) if f else 0 for f in freq]


def canonical(lengths):
    """each symbol's code, its bits reversed for writing low bit first"""
    count = [0] * 16
    for n in lengths:
        if n:
            count[n] += 1
    code, nxt = 0, [0] * 16
    for b in range(1, 16):
        code = (code + count[b - 1]) << 1
        nxt[b] = code
    out = [0] * len(lengths)
    for s, n in enumerate(lengths):
        if n:
            out[s] = int(format(nxt[n], f"0{n}b")[::-1], 2)
            nxt[n] += 1
    return out


class Bits:
    def __init__(self):
        self.out, self.acc, self.n = bytearray(), 0, 0

    def put(self, value, count):
        self.acc |= value << self.n
        self.n += count
        while self.n >= 8:
            self.out.append(self.acc & 0xFF)
            self.acc >>= 8
            self.n -= 8

    def done(self):
        if self.n:
            self.out.append(self.acc & 0xFF)
        return bytes(self.out)


def deflate(data):
    """data as one block of raw deflate, with codes made for it"""
    tokens = matches(data)
    lit, dst = [0] * 286, [0] * 30
    for t in tokens:
        if isinstance(t, int):
            lit[t] += 1
        else:
            lit[257 + LEN_CODE[t[0]]] += 1
            dst[dist_code(t[1])] += 1
    lit[256] = 1                                # the end of the block
    llen, dlen = code_lengths(lit, 15), code_lengths(dst, 15)
    nlit = max(257, max(s for s in range(286) if llen[s]) + 1)
    ndist = max(1, max(s for s in range(30) if dlen[s]) + 1)
    # the code lengths, with runs as 16 (the one before, again), 17 and 18 (zeros)
    seq, runs = llen[:nlit] + dlen[:ndist], []
    i = 0
    while i < len(seq):
        v, j = seq[i], i
        while j < len(seq) and seq[j] == v:
            j += 1
        run = j - i
        if v == 0:
            while run >= 11:
                k = min(run, 138)
                runs.append((18, k - 11, 7))
                run -= k
            if run >= 3:
                runs.append((17, run - 3, 3))
                run = 0
        else:
            runs.append((v, 0, 0))
            run -= 1
            while run >= 3:
                k = min(run, 6)
                runs.append((16, k - 3, 2))
                run -= k
        runs += [(v, 0, 0)] * run
        i = j
    cfreq = [0] * 19
    for sym, _, _ in runs:
        cfreq[sym] += 1
    clen = code_lengths(cfreq, 7)
    ncl = 19
    while ncl > 4 and clen[CL_ORDER[ncl - 1]] == 0:
        ncl -= 1
    lcode, dcode, ccode = canonical(llen), canonical(dlen), canonical(clen)
    b = Bits()
    b.put(1, 1)                                 # the last block
    b.put(2, 2)                                 # with codes made for this data
    b.put(nlit - 257, 5)
    b.put(ndist - 1, 5)
    b.put(ncl - 4, 4)
    for k in range(ncl):
        b.put(clen[CL_ORDER[k]], 3)
    for sym, extra, nbits in runs:
        b.put(ccode[sym], clen[sym])
        if nbits:
            b.put(extra, nbits)
    for t in tokens:
        if isinstance(t, int):
            b.put(lcode[t], llen[t])
        else:
            length, dist = t
            c = LEN_CODE[length]
            b.put(lcode[257 + c], llen[257 + c])
            if LEN_EXTRA[c]:
                b.put(length - LEN_BASE[c], LEN_EXTRA[c])
            d = dist_code(dist)
            b.put(dcode[d], dlen[d])
            if DIST_EXTRA[d]:
                b.put(dist - DIST_BASE[d], DIST_EXTRA[d])
    b.put(lcode[256], llen[256])
    out = b.done()
    if zlib.decompress(out, -15) != data:
        sys.exit("lua-embed.py: a deflated script doesn't inflate to the same bytes. Please report it")
    return out


# ---- the header ----------------------------------------------------------------------
def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    out, base, files = sys.argv[1], os.path.abspath(sys.argv[2]), sys.argv[3:]
    entries = []
    seen = set()
    for path in files:
        full = os.path.abspath(path)
        name = os.path.relpath(full, base).replace(os.sep, "/")
        if name.startswith(".."):
            sys.exit(f"lua-embed.py: {path} isn't under {base}")
        if name in seen:
            sys.exit(f"lua-embed.py: {name} twice")
        seen.add(name)
        data = open(full, "rb").read()
        if name.endswith(".lua") and data.startswith(b"\x1bLua"):
            sys.exit(f"lua-embed.py: {path} is compiled Lua. The cart runs source files")
        packed = deflate(data) if name.endswith(".lua") and data else None
        entries.append((name, data, packed if packed is not None and len(packed) < len(data) else None))
    saved = sum(len(d) - len(p) for _, d, p in entries if p is not None)
    deflated = saved > INFLATER_COST
    lines = ["// made by tools/lua-embed.py: don't edit", ""]
    table = []
    for i, (name, data, packed) in enumerate(entries):
        stored = packed if deflated and packed is not None else data
        body = ",".join(str(b) for b in stored) or "0"
        lines.append(f"static const unsigned char cvlua_app_{i}[] = {{{body}}};")
        table.append(f'    {{"{name}", cvlua_app_{i}, {len(data)}, {len(stored) if stored is not data else 0}}},')
    lines += ["", "static const cvlua_file_t cvlua_app[] = {"] + table + ["};",
              f"#define CVLUA_APP_COUNT {len(files)}",
              f"#define CVLUA_APP_DEFLATED {int(deflated)}" + (f"     // {saved} bytes saved" if deflated else ""), ""]
    text = "\n".join(lines)
    try:
        if open(out).read() == text:
            return
    except OSError:
        pass
    with open(out, "w") as f:
        f.write(text)


if __name__ == "__main__":
    main()
