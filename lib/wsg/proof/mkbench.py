"""mkbench.py LOG SAMPLES PROM|- TYPE CLOCK LATCH SECONDS OUT -- lib/wsg's
proof (prove.sh bench): a game's WSG writes from wsglog.lua's log, packed
for bench.c, from the start to the end of the SECONDS with the most sound
(MAME's samples say where). Writes of the value already there do nothing
(not even an update), so before those seconds they're left out. Prints the
list armcount.py should count from."""
import array
import struct
import sys

log, samples, prom, typ, clock, latch, secs, out = sys.argv[1:9]
secs, rate = int(secs), 192000
s = array.array('f')
s.frombytes(open(samples, 'rb').read())
per = [sum(1 for x in s[i:i + rate] if x) for i in range(0, len(s) - rate, rate)]
best = max(range(len(per) - secs), key=lambda i: sum(per[i:i + secs]))
t0, t1 = best * rate, (best + secs) * rate
ev, regs = [], [0] * 64
for ln in open(log):
    p = ln.split()
    k, t = p[0], int(p[1])
    if t >= t1:
        break
    if k == 'W':
        r, v = int(p[2]), int(p[3])
        if typ == '0':
            v &= 15
        same, regs[r] = regs[r] == v, v
        if not (same and t < t0):
            ev.append((t, 0, r, v))
    elif k == 'V':
        ev.append((t, 1, int(p[2]), int(p[3])))
    elif k == 'E':
        ev.append((t, 2, 0, int(p[2])))
pb = open(prom, 'rb').read()[:256] if prom != '-' else bytes(256)
data = struct.pack('<8I', len(ev), int(typ), int(clock), int(latch), t0, t1, int(prom != '-'), 0) + pb
data += b''.join(struct.pack('<IBBBB', t, k, r, v, 0) for t, k, r, v in ev)
if len(data) > 440 * 1024:
    sys.exit(f"mkbench.py: {len(data)} bytes, more than bench.c's bench_data")
open(out, 'wb').write(data)
first = t0 * 3579545 // (rate * 60236) + 1    # the lists: 60,236 console cycles each
print(f"{first} {first + secs * 3579545 // 60236}")
print(f"mkbench.py: {len(ev)} writes; counted: {t0 // rate}-{t1 // rate} s, {sum(per[best:best + secs]) / rate:.1f} s of it with sound", file=sys.stderr)
