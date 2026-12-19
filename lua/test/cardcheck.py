#!/usr/bin/env python3
"""cardcheck.py LUA_FOLDER ERROR.lua

What lua/test/run.sh's card test leaves in the card's /Lua folder, read on
this computer: the files and folders files.lua made (and the file it
deleted), and error.lua as the editor saved it. Prints ok, or what is wrong.
"""
import os
import sys

folder, original = sys.argv[1], open(sys.argv[2], "rb").read()
wrong = []
d = open(os.path.join(folder, "DATA.BIN"), "rb").read()
if len(d) != 1000 or d[510:516] != b"ACROSS" or sum(d) != sum(b"ACROSS"):
    wrong.append("DATA.BIN")
r = open(os.path.join(folder, "RUNS.SAV"), "rb").read()
if len(r) != 4008 or r[:4] != b"LSV1" or r[4:8] != bytes([1, 0, 0, 0]) or r[8:9] != b"3":
    wrong.append("RUNS.SAV")
s = open(os.path.join(folder, "SIZES.SAV"), "rb").read()
if len(s) != 4008 or s[:8] != b"LSV1" + (601).to_bytes(4, "little") or s[8:609] != b"b" * 600 + b"3" or any(s[609:]):
    wrong.append("SIZES.SAV")
new = os.path.join(folder, "NEWDIR")
if not os.path.isdir(new) or [n for n in os.listdir(new) if not n.startswith(".")]:
    wrong.append("NEWDIR, an empty folder")
try:
    d = open(os.path.join(folder, "NEST", "ONE", "TWO", "DEEP.SAV"), "rb").read()
except OSError:
    d = b""
if d[:8] != b"LSV1" + bytes([4, 0, 0, 0]) or d[8:12] != b"deep":
    wrong.append("NEST/ONE/TWO/DEEP.SAV")
e = open(os.path.join(folder, "error.lua"), "rb").read()
if e != b"x\n" + original:
    wrong.append(f"error.lua ({len(e)} bytes, {len(original) + 2} wanted)")
for gone in ("GONE.BIN", "OLD.TXT"):
    if any(n.upper() == gone for n in os.listdir(folder)):
        wrong.append(gone + ", which files.lua deleted, is still there")
left = [n for n in os.listdir(folder) if n.upper().startswith("EDITSAV")]
if left:
    wrong.append("the editor's spare file is still there: " + " ".join(left))
print("ok" if not wrong else "; ".join(wrong))
