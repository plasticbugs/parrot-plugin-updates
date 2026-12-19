#!/usr/bin/env python3
"""cvkernel_sim.py -- core 1's bus loop of a screen plugin (cvkernel.c), run
against bus cycles shaped like PSG Synth's kernel (midihello.asm).

    python3 -I cvkernel_sim.py PLUGIN.elf [--ops N] [--seeds N] [--bounce [--hit P]]
            [--mhz N] [--model M] [--quiet] [--old]

The cart's side is the plugin's object code (cvkernel.c's serve and
on_header), run by cvserve_sim.py's Thumb-2 interpreter with its cycle
counts. The console's side is made up in the kernel's shapes: its code and
operands in the fixed part ($8024-$87FF, opcode fetches followed by the way
to the refresh address), the mailbox ($8F00-$8F1F) and the list ($9000-$9FFF)
read as data, the reports (two reads of $8F80-$8FFF each), I/O, RAM; and at
the end a RESET (the BIOS reading the header, $8000 and $8001). That is the
quiet layout, all in the kernel's 8K; --old has the mailbox at $FF00, the
reports at $FF80 and the lists at $A000 up, as kernels before it did.

Checked: every cart read has the right byte from set-up time before the Z80
samples it; every report read is counted once, with its address, and
nothing else is; no RESET is seen before the real one, and that one is.
--bounce and --hit, --mhz and --model are cvframes_sim.py's.
"""
import argparse, bisect, os, random, sys

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', '..', 'sdplayer', 'test'))
sys.path.insert(0, here)
import cvserve_sim as cs
import cvframes_sim as fs                  # (its faster instruction parsing, and its CPU)

NCART = cs.NCART


class CPU(fs.CPU):
    def step(self):
        pc = self.r[15]
        if pc in self.code and not self.it:
            mn, ops, size, _ = self.code[pc]
            b = mn.split('.')[0]
            p = [x.strip() for x in ops.split(',')]
            if b in ('lsr', 'lsl') and len(p) == 3 and not p[2].startswith('#'):     # a shift by a register
                n = self.r[self.reg(p[2])] & 0xff
                v = self.r[self.reg(p[1])]
                self.r[self.reg(p[0])] = (v >> n if b == 'lsr' else v << n) & 0xffffffff if n < 32 else 0
                self.r[15] = pc + size; self.t += cs.CYCLE; return
        super().step()


def image_byte(a):                         # what the image holds at cart address a ($8000-$FFFF)
    return (a * 0x9E3779B1 >> 13) & 0xff


# the kernel's map (mailbox.h): the mailbox, its reports, the list, and the list's size
QUIET = (0x8f00, 0x8f80, 0x9000, 0x1000)
OLD = (0xff00, 0xff80, 0xa000, 0x2000)
LAYOUT = QUIET


def program(bus, rng, ops):
    """the kernel's bus cycles; returns the report reads as (index into
    bus.checks, cart address), and when the RESET's header read starts"""
    mb, rep, lst, lsize = LAYOUT
    R = [0]
    reports = []
    def m1(a):
        R[0] = (R[0] + 1) & 0x7f
        bus.cycle('m1', a, R[0])
    for _ in range(ops):
        k = rng.random()
        pc = 0x8024 + rng.randrange(0x7d0)         # (past the header and the vectors: the kernel never runs at $8000)
        if k < 0.30:                       # code: an instruction or two, with an operand
            m1(pc); bus.cycle('rd', pc + 1)
            if rng.random() < 0.5: m1(pc + 2)
        elif k < 0.45:                     # ld a,(nn) from the mailbox
            m1(pc); bus.cycle('rd', pc + 1); bus.cycle('rd', pc + 2); bus.cycle('rd', mb + rng.randrange(0x20))
        elif k < 0.60:                     # the list: a byte to the VDP (outi), one each 30 T or more
            m1(pc); m1(pc + 1); bus.idle(1); bus.cycle('rd', lst + rng.randrange(lsize)); bus.cycle('io', 0x00be)
            bus.idle(rng.randrange(4, 12))
        elif k < 0.68:                     # a report: ld a,(hl) twice at the reports' 128, then ret
            a = rep + rng.randrange(0x80)
            for _ in range(2):
                m1(pc); reports.append((len(bus.checks), a)); bus.cycle('rd', a)
            m1(pc + 1); bus.cycle('rd', 0x73fe); bus.cycle('rd', 0x73ff)
        elif k < 0.78:                     # I/O: the PSG, the VDP, the controllers
            m1(pc); bus.cycle('rd', pc + 1); bus.cycle('io', rng.choice([0x00ff, 0x00bf, 0x00fc, 0x00c0, 0x0080]))
            if rng.random() < 0.3: bus.idle(29)        # (the PSG's READY)
        elif k < 0.88:                     # RAM: the stack and the kernel's counters
            m1(pc); bus.cycle('rd', 0x7000 + rng.randrange(8)); bus.cycle('wr', 0x7000 + rng.randrange(8))
        elif k < 0.95:                     # low addresses ($80xx), where the lines read 0 on the way to refresh
            m1(0x8000 + rng.randrange(1, 0x80)); bus.cycle('rd', 0x8000 + rng.randrange(1, 0x100))
        else:                              # the vertical blank's wait: a quiet bus
            m1(pc); bus.cycle('rd', 0x7000); bus.idle(rng.randrange(20, 200))
    bus.idle(500)
    reset_t = bus.t                        # RESET: the BIOS reads the header
    bus.cycle('rd', 0x8000); bus.cycle('rd', 0x8001)
    bus.idle(200)
    return reports, reset_t


def run(elf, seed, ops, bounce=0.0, quiet=False, model='nominal', slack=0.0):
    rng = random.Random(seed)
    bus = cs.Bus(model, rng)
    reports, reset_t = program(bus, rng, ops)
    bus.finish()

    cpu = CPU(elf, ['serve', 'on_header'])
    sym = cpu.sym
    img_at = sym['rom_ram'][0]
    img = bytearray(0x8000)
    for a in range(0x8000): img[cs.raw(a)] = image_byte(0x8000 | a)
    cpu.banks = [(img_at, img)]
    lg = cs.LINE_GPIO
    rep = LAYOUT[1] - 0x8000               # (mailbox_setup(): A7-A14 as REPORT_BASE has them, nCART low)
    win_val = sum(1 << lg[l] for l in range(7, 15) if rep >> l & 1)
    win_mask = sum(1 << lg[l] for l in range(7, 15)) | NCART
    for name, v in (('win_mask', win_mask), ('win_val', win_val), ('a5_gpio', lg[5]), ('a6_gpio', lg[6])):
        cpu.ram[sym[name][0]] = v
    rep, rep_n = sym['report'][0], sym['report_n'][0]
    traced = {v[0] & ~1 for k, v in sym.items() if k == 'serve_traced' or k.startswith('serve_traced.')}
    cpu.r[13], cpu.r[14], cpu.r[15] = 0x20080f00, cs.RET | 1, sym['serve'][0] & ~1

    T0_US = [5_000_000]
    brng = random.Random(seed + 1000)
    falls = sorted(t for t, kk, x in bus.ev if kk == 15 and x == 0)
    chg = [-1e9, None]
    last = []                              # the last samples (with SIMDEBUG, all of them)
    debug = bool(os.environ.get('SIMDEBUG'))
    def mmio_r(a):
        if a == cs.SIO_IN:
            ts = cpu.t - 2 * cs.CYCLE
            v = bus.pins(ts)
            if bounce:
                hit = False
                if chg[0] - 5 <= ts <= chg[0] + 30 and not bus.pins(chg[0]) & NCART: hit = brng.random() < 0.6 * bounce
                i = bisect.bisect_right(falls, ts) - 1
                if i >= 0 and ts - falls[i] <= 30 and brng.random() < 0.5 * bounce: hit = True
                if hit:
                    for g in range(16):
                        if brng.random() < 0.2: v ^= 1 << g
            last.append((ts, v))           # (as the loop saw it)
            if not debug: del last[:-12]
            return v
        if a == cs.TIMER: return T0_US[0] + int(cpu.t / 1000)
        raise KeyError(hex(a))
    def mmio_w(a, v):
        assert a == cs.SIO_OUT, hex(a)
        cpu.outs.append((cpu.t + 3 * cs.CYCLE, v >> 16 & 0xff))
        if chg[1] != v >> 16 & 0xff: chg[0], chg[1] = cpu.t + 3 * cs.CYCLE, v >> 16 & 0xff
    cpu.mmio_r, cpu.mmio_w = mmio_r, mmio_w

    booted = False
    reset_at = None
    counted = []                           # (t, kind, pins) each time a report is counted
    last_n = [0, 0, 0, 0]
    entry = sym['serve'][0] & ~1
    top = min(a for a, c in cpu.code.items() if a > entry and c[0] == 'ldr' and c[1].endswith('#4]'))
    seen = None
    while cpu.t < bus.t:
        pc = cpu.r[15]
        if pc in traced:
            if not booted:                 # serve_traced(rom_ram, HT_Y_BOOT): the kernel boots
                booted = True
                T0_US[0] += 2_000_000      # (a second on: a header read now is RESET)
                cpu.r[15] = cpu.r[14] & ~1
                cpu.t += 3 * cs.CYCLE
                continue
            reset_at = cpu.t               # serve_traced(handoff_ram, HT_Y_RESET)
            break
        if pc == top and booted:           # a quiet bus: whole turns at a time
            nxt = bus.times[min(bisect.bisect_right(bus.times, cpu.t), len(bus.times) - 1)]
            snap = tuple(cpu.r[4:13])
            if seen and seen[0] == snap and nxt - cpu.t > 50000 and bus.pins(cpu.t) & NCART:
                period = cpu.t - seen[1]
                n = int((nxt - cpu.t - 2000) / period)
                if 0 < period < 400 and n > 0: cpu.t += n * period
            seen = (snap, cpu.t)
        cpu.step()
        for k in range(4):
            n = cpu.ram.get(rep_n + 4 * k, 0)
            if n != last_n[k]:
                last_n[k] = n
                counted.append((cpu.t, k, cpu.ram.get(rep + 4 * k, 0)))

    # the bytes, as cvframes_sim.py checks them
    HCT245 = 25
    ot = [o[0] for o in cpu.outs]
    worst = {'m1': 1e9, 'rd': 1e9}
    bad = []
    for (ts, setup, a, kind) in bus.checks:
        if ts >= reset_t: break
        want = image_byte(a | 0x8000)
        need = ts - setup - HCT245
        j = bisect.bisect_right(ot, ts - HCT245) - 1
        i = j
        while i >= 0 and cpu.outs[i][1] == want: i -= 1
        since = ot[i + 1] if i + 1 <= j else None
        margin = need - since if since is not None else -1e9
        worst[kind] = min(worst[kind], margin)
        if margin < -slack: bad.append((ts, a, kind, margin))
    # the reports: each read counted once, as itself, while it lasts
    missed = wrong = 0
    ci = 0
    for idx, a in reports:
        ts = bus.checks[idx][0]
        lo, hi = ts - 2.5 * cs.T, ts + 1.5 * cs.T     # (the read's cycle, from its address to nCART's rise)
        while ci < len(counted) and counted[ci][0] < lo: wrong += 1; ci += 1
        if ci < len(counted) and counted[ci][0] <= hi:
            pins = counted[ci][2] & 0xffff
            k = (a >> 5 & 1) | (a >> 6 & 1) << 1
            if pins != cs.raw(a & 0x7fff) or counted[ci][1] != k: wrong += 1
            ci += 1
        else:
            missed += 1
            if debug:                      # the samples in that read
                print('    report $%04X missed: pins %04X; counted near it: %s' % (a, cs.raw(a & 0x7fff),
                      ['%.1f ns k%d %04X' % (c[0] - ts, c[1], c[2] & 0xffff) for c in counted if abs(c[0] - ts) < 3000]))
                for t, v in last:
                    if lo - 300 < t < hi: print('      %8.1f ns: %04X' % (t - ts, v & 0xffff))
    wrong += sum(1 for c in counted[ci:] if c[0] < reset_t)
    early_reset = reset_at is not None and reset_at < reset_t
    if early_reset and debug:              # the samples that made it, and the bus then
        last = [x for x in last if x[0] > reset_at - 1200]
        t0 = last[0][0]
        for ts, v in last: print('      sample %8.1f ns: pins %04X' % (ts - t0, v & 0xffff))
        for (ts, setup, a, kind) in bus.checks:
            if t0 - 2000 < ts < t0 + 1000: print('      %s $%04X sampled by the Z80 at %8.1f ns' % (kind, a | 0x8000, ts - t0))
        for t, kk, x in bus.ev:
            if t0 - 300 < t < t0 + 400: print('      %8.1f ns: %s -> %d' % (t - t0, 'nCART' if kk == 15 else 'A%d' % kk, x))
    no_reset = reset_at is None
    ok = not bad and not missed and not wrong and not early_reset and not no_reset
    if not quiet or not ok:
        print('  cvkernel.c seed %-3d: %d cart reads, %d report reads | reports missed %d, wrong %d%s%s | wrong bytes %d | margin: opcode %4.0f ns, data %4.0f ns'
              % (seed, sum(1 for c in bus.checks if c[0] < reset_t), len(reports), missed, wrong,
                 ', a false RESET at %.1f us' % (reset_at / 1000) if early_reset else '', ', the RESET NOT SEEN' if no_reset else '',
                 len(bad), worst['m1'], worst['rd']))
        for ts, a, kind, m in bad[:int(os.environ.get('NBAD', '4'))]:
            print('      $%04X (%s) at %.1f us: %s' % (a | 0x8000, 'opcode' if kind == 'm1' else 'data', ts / 1000,
                                                      'late by %.0f ns' % -m if m > -1e8 else 'the wrong byte'))
    return ok, len(bad), worst, early_reset


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('elf')
    ap.add_argument('--ops', type=int, default=4000)
    ap.add_argument('--seed', type=int, default=None)
    ap.add_argument('--seeds', type=int, default=2)
    ap.add_argument('--bounce', action='store_true')
    ap.add_argument('--hit', type=float, default=1.0)
    ap.add_argument('--slack', type=float, default=None, help="ns a byte may be late by (0; with --bounce 30, as cvframes_sim.py)")
    ap.add_argument('--mhz', type=float, default=150)
    ap.add_argument('--model', default='nominal', choices=['nominal', 'early', 'slow', 'late'])
    ap.add_argument('--quiet', action='store_true')
    ap.add_argument('--old', action='store_true', help="the old layout: the mailbox at $FF00, the lists at $A000 up")
    a = ap.parse_args()
    cs.set_mhz(a.mhz)
    if a.old: LAYOUT = OLD
    fails = nbad = resets = 0
    w = {'m1': 1e9, 'rd': 1e9}
    for s in ([a.seed] if a.seed is not None else range(a.seeds)):
        ok, b, worst, er = run(a.elf, s, a.ops, a.hit if a.bounce else 0.0, a.quiet, a.model,
                               a.slack if a.slack is not None else 30.0 if a.bounce else 0.0)
        fails += not ok; nbad += b; resets += er
        for k in w: w[k] = min(w[k], worst[k])
    print('cvkernel.c at %g MHz, %s bus%s, %s layout: wrong bytes %d, false RESETs %d; smallest margin: opcode %.0f ns, data %.0f ns'
          % (a.mhz, a.model, ', disturbed pins' if a.bounce else '', 'old' if a.old else 'quiet', nbad, resets, w['m1'], w['rd']))
    print('cvkernel_sim: %s' % ('ok' if not fails else '%d run(s) FAILED' % fails))
    sys.exit(1 if fails else 0)
