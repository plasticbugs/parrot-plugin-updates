#!/usr/bin/env python3
"""mkpadtable.py -- the pad table (cvpadtab.h): padtable.txt to its binary, and back.

  python3 mkpadtable.py padtable.txt --bin padtable.bin     the binary
  python3 mkpadtable.py padtable.txt --c padtable.h         the binary as a C array (cvpt_fw_table)
  python3 mkpadtable.py padtable.txt                        check it, and say what it holds
  python3 mkpadtable.py --dump padtable.bin                 the binary as padtable.txt's lines

The lines are described at the top of padtable.txt. The limits are the
interpreter's (cvpadtab.h): an entry that breaks one is an error here, as
the cart would skip it.
"""
import argparse
import binascii
import struct
import sys

FORMAT, VERSION, HDR = 1, 1, 20
IN_MAX, NAME_MAX, SEND_MAX, VOUT_MAX = 80, 17, 64, 32
OP_SEND, OP_WAIT, OP_DELAY, OP_CAL = 0x01, 0x02, 0x03, 0x04
OP_REPORT, OP_BUTTONS, OP_HAT, OP_STICK = 0x10, 0x11, 0x12, 0x13
EPS = ["vout", "hidout", "feature", "ctrl"]
SRCS = ["vin", "hid", "ctrl"]
LAYOUTS = {"nsw12": 1}
BUTTONS = ["up", "down", "left", "right", "south", "east", "west", "north", "l", "r", "zl", "zr", "minus", "plus",
           "home", "capture", "lstick", "rstick"]
AXES = ["lx", "ly", "rx", "ry"]
S_SIGNED, S_INVERT, S_BE = 0x04, 0x08, 0x10
F_LIVE = 1
CAL_REQUIRED = 1
NAME_CHARS = set("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 -.+/'()&!")


class Bad(Exception):
    pass


def num(s):
    try:
        return int(s, 0)
    except ValueError:
        raise Bad("not a number: %r" % s)


def hexbyte(s):
    if len(s) != 2:
        raise Bad("not a byte (two hex digits): %r" % s)
    try:
        return int(s, 16)
    except ValueError:
        raise Bad("not a byte (two hex digits): %r" % s)


def pairs(words):
    out = b""
    for w in words:
        if "=" not in w:
            raise Bad("not offset=byte: %r" % w)
        o, v = w.split("=", 1)
        o = num(o)
        if not 0 <= o <= 255:
            raise Bad("offset out of range: %r" % w)
        out += bytes([o, hexbyte(v)])
    return out


def op(code, payload):
    if len(payload) > 255:
        raise Bad("op too long")
    return bytes([code, len(payload)]) + payload


def keyed(words, keys):
    """words as key value ... (flags with no value in keys[None])"""
    out, flags, i = {}, set(), 0
    while i < len(words):
        w = words[i]
        if w in keys.get(None, ()):
            flags.add(w)
            i += 1
        elif w in keys:
            if i + 1 >= len(words):
                raise Bad("%s needs a value" % w)
            out[w] = words[i + 1]
            i += 2
        else:
            raise Bad("don't know %r" % w)
    return out, flags


class Entry:
    def __init__(self, name, line):
        self.name, self.line = name, line
        self.vid = self.pid = None
        self.bcd = (0, 0xFFFF)
        self.in_itf, self.cmd_itf = 0xFF, 0xFF
        self.reply_ms, self.quiet_ms, self.starts = 500, 0, 3
        self.flags, self.need = 0, None
        self.lights = None
        self.start, self.inp = [], []       # (code, payload)
        self.report_min = 0

    def add(self, words):
        k, a = words[0], words[1:]
        if k == "match":
            if not a or ":" not in a[0]:
                raise Bad("match VID:PID")
            v, p = a[0].split(":", 1)
            self.vid, self.pid = int(v, 16), int(p, 16)
            kv, _ = keyed(a[1:], {"bcd": 1, "itf": 1})
            if "bcd" in kv:
                lo, hi = kv["bcd"].split("-", 1)
                self.bcd = (int(lo, 16), int(hi, 16))
            if "itf" in kv:
                self.in_itf = num(kv["itf"])
        elif k == "commands":
            kv, _ = keyed(a, {"itf": 1})
            self.cmd_itf = num(kv["itf"])
        elif k == "timing":
            kv, _ = keyed(a, {"reply": 1, "quiet": 1, "starts": 1})
            self.reply_ms = num(kv.get("reply", self.reply_ms))
            self.quiet_ms = num(kv.get("quiet", self.quiet_ms))
            self.starts = num(kv.get("starts", self.starts))
        elif k == "live":
            self.flags |= F_LIVE
        elif k == "need":
            self.need = num(a[0])
        elif k == "lights":
            if len(a) != 8:
                raise Bad("lights: 8 bytes, players 1-8")
            self.lights = bytes(hexbyte(x) for x in a)
        elif k == "send":
            if not a or a[0] not in EPS:
                raise Bad("send " + "|".join(EPS))
            ep, data, light = EPS.index(a[0]), b"", 0xFF
            for x in a[1:]:
                if x.upper() == "P":
                    if light != 0xFF:
                        raise Bad("one P a send")
                    if self.lights is None:
                        raise Bad("P with no lights before it")
                    light = len(data)
                    data += b"\0"
                else:
                    data += bytes([hexbyte(x)])
            if not data:
                raise Bad("send: no bytes")
            if len(data) > SEND_MAX:
                raise Bad("send: %d bytes, at most %d" % (len(data), SEND_MAX))
            if ep == 0 and len(data) > VOUT_MAX:
                raise Bad("send vout: %d bytes, at most %d" % (len(data), VOUT_MAX))
            if ep == 0 and self.cmd_itf == 0xFF:
                raise Bad("send vout with no commands itf")
            if ep == 3 and len(data) < 8:
                raise Bad("send ctrl: the 8 setup bytes first")
            pay = bytes([ep, light]) + (self.lights if light != 0xFF else b"") + data
            self.start.append((OP_SEND, pay))
        elif k == "wait":
            if not a or a[0] not in SRCS:
                raise Bad("wait " + "|".join(SRCS))
            src, rest, mn = SRCS.index(a[0]), a[1:], 0
            if rest[:1] == ["min"]:
                mn, rest = num(rest[1]), rest[2:]
            if src == 0 and self.cmd_itf == 0xFF:
                raise Bad("wait vin with no commands itf")
            self.start.append((OP_WAIT, bytes([src, mn]) + pairs(rest)))
        elif k == "delay":
            self.start.append((OP_DELAY, struct.pack("<H", num(a[0]))))
        elif k == "cal":
            if len(a) < 4 or a[0] not in ("left", "right") or a[1] not in LAYOUTS or a[2] != "at":
                raise Bad("cal left|right nsw12 at <offset> ...")
            stick, layout, at = ("left", "right").index(a[0]), LAYOUTS[a[1]], num(a[3])
            rest, conds = a[4:], []
            if "if" in rest:
                conds = rest[rest.index("if") + 1:]
                rest = rest[:rest.index("if")]
            kv, fl = keyed(rest, {"centre": 1, "span": 1, None: ("required",)})
            c = [num(x) for x in kv.get("centre", "1000-3100").split("-")]
            s = [num(x) for x in kv.get("span", "400-2047").split("-")]
            if not self.start or self.start[-1][0] not in (OP_WAIT, OP_CAL):
                raise Bad("cal comes after its wait")
            pay = bytes([stick, layout, at, CAL_REQUIRED if "required" in fl else 0])
            pay += struct.pack("<4H", c[0], c[1], s[0], s[1]) + pairs(conds)
            self.start.append((OP_CAL, pay))
        elif k == "report":
            if self.inp:
                raise Bad("report comes first in the report's lines")
            kv, _ = keyed(a[1:], {"min": 1})
            rid = 0xFF if a[0] == "any" else hexbyte(a[0])
            self.report_min = num(kv.get("min", "1"))
            self.inp.append((OP_REPORT, bytes([rid, self.report_min])))
        elif k == "buttons":
            if not a or not a[0].endswith(":") or len(a) != 9:
                raise Bad("buttons <offset>: and 8 names")
            off, codes = num(a[0][:-1]), []
            for n in a[1:]:
                low = n.startswith("!")
                n = n[1:] if low else n
                if n == "-":
                    codes.append(0xFF)
                    continue
                if n in BUTTONS:
                    c = BUTTONS.index(n)
                elif len(n) == 2 and n[0] == "x" and n[1] in "01234567":
                    c = 24 + int(n[1])
                else:
                    raise Bad("no button %r" % n)
                codes.append(c | (0x80 if low else 0))
            self.need_byte(off, 1)
            self.inp.append((OP_BUTTONS, bytes([off] + codes)))
        elif k == "hat":
            off = num(a[0])
            kv, _ = keyed(a[1:], {"shift": 1, "first": 1})
            sh, first = num(kv.get("shift", "0")), num(kv.get("first", "0"))
            if not 0 <= sh < 8:
                raise Bad("hat shift 0-7")
            self.need_byte(off, 1)
            self.inp.append((OP_HAT, bytes([off, sh, first])))
        elif k == "stick":
            if not a or a[0] not in AXES:
                raise Bad("stick " + "|".join(AXES))
            kv, fl = keyed(a[1:], {"at": 1, "shift": 1, "bits": 1, "centre": 1, "span": 1, "dead": 1,
                                   None: ("signed", "invert", "be")})
            off, sh, bits = num(kv["at"]), num(kv.get("shift", "0")), num(kv["bits"])
            if not 0 <= sh < 8 or not 1 <= bits <= 16:
                raise Bad("stick: shift 0-7, bits 1-16")
            f = AXES.index(a[0]) | (S_SIGNED if "signed" in fl else 0) | (S_INVERT if "invert" in fl else 0) | \
                (S_BE if "be" in fl else 0)
            self.need_byte(off, (sh + bits + 7) // 8)
            pay = bytes([f, off, sh << 4 | (bits - 1)]) + struct.pack("<HH", num(kv["centre"]) & 0xFFFF,
                                                                     num(kv["span"])) + bytes([num(kv.get("dead", "0"))])
            self.inp.append((OP_STICK, pay))
        else:
            raise Bad("don't know %r" % k)

    def need_byte(self, off, n):
        if self.report_min and off + n > self.report_min:
            raise Bad("bytes %d-%d are past the report's min %d" % (off, off + n - 1, self.report_min))

    def build(self):
        if self.vid is None:
            raise Bad("pad %s: no match line" % self.name)
        name = self.name.upper().encode("ascii") + b"\0"
        if len(name) > NAME_MAX or not set(self.name.upper()) <= NAME_CHARS:
            raise Bad("pad %r: a name of 16 characters, A-Z 0-9 and a few signs" % self.name)
        inp = b"".join(op(c, p) for c, p in self.inp)
        start = b"".join(op(c, p) for c, p in self.start)
        if len(inp) > IN_MAX:
            raise Bad("pad %s: its report's lines take %d bytes, at most %d" % (self.name, len(inp), IN_MAX))
        if not 0 <= self.starts <= 255 or not 0 < self.reply_ms <= 65535 or not 0 <= self.quiet_ms <= 65535:
            raise Bad("pad %s: timing out of range" % self.name)
        need = self.need if self.need is not None else VERSION
        hdr = struct.pack("<HBBHHHHBBBBHHBBH", 0, need, self.flags, self.vid, self.pid, self.bcd[0], self.bcd[1],
                          self.in_itf, self.cmd_itf, self.starts, len(name), self.reply_ms, self.quiet_ms, len(inp),
                          0, len(start))
        body = hdr + name + inp + start
        return struct.pack("<H", len(body)) + body[2:]


def parse(text, path="padtable.txt"):
    rev, entries, cur = None, [], None
    for n, raw in enumerate(text.splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        words = line.split()
        try:
            if words[0] == "table":
                if rev is not None or entries or cur:
                    raise Bad("table comes once, first")
                rev = num(words[1])
            elif words[0] == "pad":
                if cur:
                    raise Bad("pad inside pad %s: end it first" % cur.name)
                cur = Entry(line[3:].strip(), n)
            elif words[0] == "end":
                if not cur:
                    raise Bad("end with no pad")
                entries.append(cur.build())
                cur = None
            elif cur:
                cur.add(words)
            else:
                raise Bad("%r outside a pad" % words[0])
        except (Bad, IndexError, KeyError, ValueError) as e:
            msg = str(e) if isinstance(e, Bad) else "%s (%s)" % (line, type(e).__name__)
            raise SystemExit("%s:%d: %s" % (path, n, msg))
    if cur:
        raise SystemExit("%s: pad %s has no end" % (path, cur.name))
    if rev is None:
        raise SystemExit("%s: no table line" % path)
    return rev, entries


def table(rev, entries, flags=0):
    body = struct.pack("<HH", rev, flags) + b"".join(entries)
    length = 16 + len(body)
    return b"PADT" + struct.pack("<BBHII", FORMAT, HDR, len(entries), length, binascii.crc32(body)) + body


# ---- back to lines -------------------------------------------------------------------------
def dump(t):
    if t[:4] != b"PADT" or t[4] != FORMAT:
        raise SystemExit("not a format %d pad table" % FORMAT)
    _, _, hl, count, length, crc = struct.unpack_from("<4sBBHII", t)
    rev, flags = struct.unpack_from("<HH", t, 16)
    ok = binascii.crc32(t[16:length]) == crc
    out = ["# %d bytes, %d entries, CRC %08X %s" % (length, count, crc, "OK" if ok else "WRONG"),
           "table %d" % rev]
    at = hl
    for _ in range(count):
        (ln, need, fl, vid, pid, blo, bhi, iitf, citf, starts, nl, rms, qms, il, _r,
         sl) = struct.unpack_from("<HBBHHHHBBBBHHBBH", t, at)
        e = t[at:at + ln]
        name = e[24:24 + nl - 1].decode()
        out.append("")
        out.append("pad %s" % name)
        m = "    match %04X:%04X" % (vid, pid)
        if (blo, bhi) != (0, 0xFFFF):
            m += " bcd %04X-%04X" % (blo, bhi)
        if iitf != 0xFF:
            m += " itf %d" % iitf
        out.append(m)
        if citf != 0xFF:
            out.append("    commands itf %d" % citf)
        out.append("    timing reply %d quiet %d starts %d" % (rms, qms, starts))
        if fl & F_LIVE:
            out.append("    live")
        out.append("    need %d" % need)
        inp, start = e[24 + nl:24 + nl + il], e[24 + nl + il:24 + nl + il + sl]
        lights = None
        for code, p in ops(start):
            if code == OP_SEND:
                light, data = p[1], p[2:]
                if light != 0xFF:
                    if data[:8] != lights:
                        lights = data[:8]
                        out.append("    lights " + " ".join("%02X" % b for b in lights))
                    data = data[8:]
                b = ["P" if i == light else "%02X" % x for i, x in enumerate(data)]
                out.append("    send %s %s" % (EPS[p[0]], " ".join(b)))
            elif code == OP_WAIT:
                out.append("    wait %s min %d%s" % (SRCS[p[0]], p[1], pairtext(p[2:])))
            elif code == OP_DELAY:
                out.append("    delay %d" % struct.unpack("<H", p)[0])
            elif code == OP_CAL:
                c0, c1, s0, s1 = struct.unpack_from("<4H", p, 4)
                s = "    cal %s nsw12 at 0x%02X centre %d-%d span %d-%d" % (("left", "right")[p[0]], p[2], c0, c1,
                                                                            s0, s1)
                if p[3] & CAL_REQUIRED:
                    s += " required"
                if p[12:]:
                    s += " if" + pairtext(p[12:], True)
                out.append(s)
            else:
                out.append("    # op %02X: %s" % (code, p.hex()))
        for code, p in ops(inp):
            if code == OP_REPORT:
                out.append("    report %s min %d" % ("any" if p[0] == 0xFF else "%02X" % p[0], p[1]))
            elif code == OP_BUTTONS:
                names = []
                for c in p[1:]:
                    if c == 0xFF:
                        names.append("-")
                        continue
                    n = BUTTONS[c & 0x7F] if (c & 0x7F) < 24 else "x%d" % ((c & 0x7F) - 24)
                    names.append(("!" if c & 0x80 else "") + n)
                out.append("    buttons %d: %s" % (p[0], " ".join(names)))
            elif code == OP_HAT:
                out.append("    hat %d shift %d first %d" % (p[0], p[1], p[2]))
            elif code == OP_STICK:
                centre, span = struct.unpack_from("<HH", p, 3)
                s = "    stick %s at %d" % (AXES[p[0] & 3], p[1])
                if p[2] >> 4:
                    s += " shift %d" % (p[2] >> 4)
                s += " bits %d" % ((p[2] & 15) + 1)
                for f, n in ((S_SIGNED, "signed"), (S_INVERT, "invert"), (S_BE, "be")):
                    if p[0] & f:
                        s += " " + n
                s += " centre %d span %d" % (centre, span)
                if p[7]:
                    s += " dead %d" % p[7]
                out.append(s)
            else:
                out.append("    # op %02X: %s" % (code, p.hex()))
        out.append("end")
        at += ln
    return "\n".join(out) + "\n"


def ops(b):
    i = 0
    while i + 2 <= len(b):
        yield b[i], b[i + 2:i + 2 + b[i + 1]]
        i += 2 + b[i + 1]


def pairtext(p, hexoff=False):
    return "".join((" 0x%02X=%02X" if hexoff else " %d=%02X") % (p[i], p[i + 1]) for i in range(0, len(p), 2))


def c_array(t, src):
    lines = ["// padtable.h -- the firmware's pad table, made by sdk/mkpadtable.py from %s: don't edit" % src,
             "// (cvpadtab.h has its layout)",
             "#pragma once",
             "#include <stdint.h>",
             "",
             "#define CVPT_FW_TABLE_LEN %d" % len(t),
             "static const uint8_t cvpt_fw_table[%d] __attribute__((aligned(4))) = {" % len(t)]
    for i in range(0, len(t), 16):
        lines.append("    " + " ".join("0x%02X," % b for b in t[i:i + 16]))
    lines.append("};")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("src", nargs="?", help="padtable.txt")
    ap.add_argument("--bin", help="write the binary here")
    ap.add_argument("--c", help="write it as a C header here")
    ap.add_argument("--dump", help="a binary table to print as lines")
    a = ap.parse_args()
    if a.dump:
        sys.stdout.write(dump(open(a.dump, "rb").read()))
        return
    if not a.src:
        ap.error("padtable.txt, or --dump")
    rev, entries = parse(open(a.src).read(), a.src)
    t = table(rev, entries)
    if a.bin:
        open(a.bin, "wb").write(t)
    if a.c:
        open(a.c, "w").write(c_array(t, a.src.split("/")[-1]))
    if not a.bin and not a.c:
        print("%s: table %d, %d entries, %d bytes, CRC %08X" % (a.src, rev, len(entries), len(t),
                                                                  struct.unpack_from("<I", t, 12)[0]))


if __name__ == "__main__":
    main()
