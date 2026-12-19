#!/usr/bin/env python3
"""listmax.py: the largest frame list in lists.bin files, against the 4K a
list has at $9000 (CVF_LIST_MAX, the quiet layout).

    tools/listmax.py build-sim/test          every lists.bin under it
    tools/listmax.py a/lists.bin b/lists.bin

Reads both formats: test/host's records ([kind 'F' or 'K'][full][seq][len16]
[4 bytes][list]) and plain [len16][list] (sdk/test/cvframes_sim.py). A
file that is neither is reported and skipped. Exits 1 if any list is over
3.5K (close to the cap) or over 4K."""
import os
import struct
import sys

CAP, NEAR = 0x1000, 3584


def parse(d):
    """('rec' or 'len16', [frame list lengths]), or None"""
    i, out = 0, []
    if d[:1] in (b"F", b"K"):
        while i + 9 <= len(d):
            kind, _full, _seq, ln = struct.unpack_from("<BBBH", d, i)
            if kind not in (0x46, 0x4B):
                break
            if kind == 0x46:
                out.append(ln)
            i += 9 + ln
        else:
            if i == len(d):
                return "rec", out
    i, out = 0, []
    while i + 2 <= len(d):
        ln = d[i] | d[i + 1] << 8
        out.append(ln)
        i += 2 + ln
    return ("len16", out) if i == len(d) else None


def files(args):
    for a in args:
        if os.path.isdir(a):
            for d, _dirs, names in os.walk(a):
                if "lists.bin" in names:
                    yield os.path.join(d, "lists.bin")
        else:
            yield a


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help"):
        print(__doc__)
        return 2
    worst, status = 0, 0
    for p in sorted(files(sys.argv[1:])):
        try:
            r = parse(open(p, "rb").read())
        except OSError as e:
            print(f"?      {p}: {e.strerror}")
            continue
        if not r:
            print(f"?      {p}: not a lists.bin this reads")
            continue
        fmt, lists = r
        if not lists:
            continue
        mx = max(lists)
        worst = max(worst, mx)
        flag = "OVER 4K" if mx > CAP else "near 4K" if mx > NEAR else "ok"
        if mx > NEAR:
            status = 1
        print(f"{mx:5d}  {flag:7}  {len(lists):7d} lists  {p}")
    print(f"largest: {worst} bytes of the {CAP} a list has at $9000")
    return status


if __name__ == "__main__":
    sys.exit(main())
