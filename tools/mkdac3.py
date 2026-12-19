#!/usr/bin/env python3
"""mkdac3.py tools/ladder.json OUT.h PREFIX -- the DAC table for a plugin's
sound: three of the SN76489's tones parked at a period of 1, their
attenuators summed, as measured on a real console (tools/ladder.json,
channels 0, 1 and 2). The table is PREFIX_dac3 and its size
PREFIXDAC3_LEVELS (the cart's Donkey Kong plugin uses dk).

LEVELS levels from 0 to TOP (in ladder.json's units, 1.0 a channel at
attenuation 0). Each level's candidates are the triples within TOL steps
of it (else its nearest), and the table is the path through them that
costs least, WEIGHT (error / step)^2 a level plus the partial sums between
neighbouring levels (the console holds each sample's first and second
write 52 T before the next: written tone 0, 1, 2, they are off by d1 + d2
and by d2), squared, in steps. Neighbouring levels then use triples that
differ little, so a small change in the sound makes small partial sums.

Each entry is tone 0's attenuation << 8 | tone 1's << 4 | tone 2's.

After the table comes the ladder it was made from, PREFIX_dac3_ladder[3][16]:
each tone's level at each attenuation (ladder.json's amp, to 4 places, as
Time Pilot's and Mappy's plugins had it by hand). A triple's level is
PREFIX_dac3_ladder[0][a0] + [1][a1] + [2][a2], 0 to about 3, in the table's
units (a level i of the table is i * PREFIXDAC3_TOP / (PREFIXDAC3_LEVELS - 1)).
A plugin needs it to pick the order of a sample's three writes, or to model
the DAC (lib/arcade's arcdac does both)."""
import json
import os
import sys

LEVELS, TOP, TOL, WEIGHT = 512, 2.40, 1.5, 0.5

if len(sys.argv) < 3 or sys.argv[1] in ("-h", "--help"):
    sys.exit(__doc__)
amp = json.load(open(sys.argv[1]))["amp"]
name = sys.argv[3] if len(sys.argv) > 3 else "dk"
NAME = name.upper()
step = TOP / (LEVELS - 1)
triples = [(t >> 8, (t >> 4) & 15, t & 15) for t in range(4096)]
level = [amp[0][a] + amp[1][b] + amp[2][c] for a, b, c in triples]

cand = []
for i in range(LEVELS):
    want = i * step
    c = [t for t in range(4096) if abs(level[t] - want) <= TOL * step]
    if not c:
        c = [min(range(4096), key=lambda t: (abs(level[t] - want), t))]
    cand.append(c)


def err(t, i):
    e = (level[t] - i * step) / step
    return WEIGHT * e * e


def glitch(p, q):
    d1 = amp[1][triples[q][1]] - amp[1][triples[p][1]]
    d2 = amp[2][triples[q][2]] - amp[2][triples[p][2]]
    return ((d1 + d2) ** 2 + d2 ** 2) / (step * step)


cost = [err(t, 0) for t in cand[0]]
back = [None]
for i in range(1, LEVELS):
    nc, bk = [], []
    for q in cand[i]:
        best, bv = 0, float("inf")
        for k, p in enumerate(cand[i - 1]):
            v = cost[k] + glitch(p, q)
            if v < bv:
                bv, best = v, k
        nc.append(bv + err(q, i))
        bk.append(best)
    cost, back = nc, back + [bk]
k = min(range(len(cost)), key=lambda j: (cost[j], j))
path = [0] * LEVELS
for i in range(LEVELS - 1, -1, -1):
    path[i] = cand[i][k]
    if i:
        k = back[i][k]

worst = max(abs(level[t] - i * step) for i, t in enumerate(path))
with open(sys.argv[2], "w") as f:
    f.write("// %s -- made by tools/mkdac3.py from %s: the DAC's %d levels,\n"
            % (os.path.basename(sys.argv[2]), os.path.basename(sys.argv[1]), LEVELS))
    f.write("// 0 to %.2f (a channel at attenuation 0 is 1.0), each as tone 0's attenuation << 8 |\n" % TOP)
    f.write("// tone 1's << 4 | tone 2's (all three parked at a period of 1). Off its level by\n")
    f.write("// %.4f at most.\n" % worst)
    f.write("#pragma once\n#include <stdint.h>\n")
    f.write("#define %sDAC3_LEVELS %d\n#define %sDAC3_TOP %.2ff\n" % (NAME, LEVELS, NAME, TOP))
    f.write("static const uint16_t %s_dac3[%sDAC3_LEVELS] = {\n" % (name, NAME))
    for i in range(0, LEVELS, 12):
        f.write("    " + ", ".join("0x%03X" % (a << 8 | b << 4 | c) for a, b, c in (triples[t] for t in path[i:i + 12])) + ",\n")
    f.write("};\n")
    f.write("// each tone's level at each attenuation 0-15 (%s's amp): a triple's level is\n"
            % os.path.basename(sys.argv[1]))
    f.write("// %s_dac3_ladder[0][a0] + [1][a1] + [2][a2]\n" % name)
    f.write("static const float %s_dac3_ladder[3][16] = {\n" % name)
    for c in range(3):
        f.write("    {" + ", ".join("%.4ff" % amp[c][a] for a in range(16)) + "},\n")
    f.write("};\n")
print("%d levels, off by %.4f at most" % (LEVELS, worst))
