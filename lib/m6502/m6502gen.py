#!/usr/bin/env python3
# license:BSD-3-Clause
# copyright-holders:Olivier Galibert
"""m6502gen.py OM6502.LST DM6502.LST OUT.H -- MAME's NMOS 6502 as C: lib/m6502/m6502_ops.h.

MAME 0.288 describes the 6502 (src/devices/cpu/m6502/om6502.lst, the
instructions, and dm6502.lst, which opcode runs which; both by Olivier
Galibert, BSD-3-Clause) as a list of steps per instruction, and builds its
core from them with m6502make.py. This does what m6502make.py does, in C:

  - "prefetch();" is prefetch_start(), the opcode read, prefetch_end(), as
    m6502make.py expands it, so the interrupt check comes after the read
  - each line with a read or a write is a bus cycle: the access, then
    icount--, and if the cycles have run out the CPU stops there. The next
    run carries on from that step, so the CPU stops and starts on exactly
    the cycles MAME's does
  - MAME keeps two copies of each instruction, one to carry on from a step
    and one without; this keeps one, with a label after each step, and
    m6502.c's resume switch jumps there
  - a line that only reads (its value thrown away) is a dummy cycle:
    DUMMY(a) for data, DUMMY_ARG(a) for the program, which m6502.c sends
    to the bus unless the board says otherwise
  - the C++ (members, casts, helpers) becomes m6502.c's names
  - with M6502_NO_UNDOC, the opcodes MAME's 6502 doesn't document run
    o_undoc_: M6502_UNDOC(c), then a NOP (MAME's nop_imp, 2 cycles)

The sha256 of the lists it was made from (MAME 0.288):
  om6502.lst 90022edb0ed1b756f615472f5141aad47a04bd120c1aad3a5a1493fb6509c3e8
  dm6502.lst 5fdcab02d2be852546ce7f7dc0ebd6d68618b91b962da2983930f57fc754d0c0

The output is #included by m6502.c three times, inside <name>_run:
M6502_OPS_RESUME (the steps a stopped instruction carries on from),
M6502_OPS_DISPATCH (which instruction an opcode runs) and M6502_OPS_BODY
(the instructions).

  python3 m6502gen.py om6502.lst dm6502.lst m6502_ops.h    (README.md)
"""
import re
import sys

# The NMOS 6502's 151 documented opcodes. The rest (MAME runs them all) are
# left out of a core built with M6502_NO_UNDOC.
DOCUMENTED = set(int(x, 16) for x in """
69 65 75 6D 7D 79 61 71  29 25 35 2D 3D 39 21 31  0A 06 16 0E 1E
90 B0 F0 24 2C 30 D0 10 00 50 70  18 D8 58 B8
C9 C5 D5 CD DD D9 C1 D1  E0 E4 EC C0 C4 CC  C6 D6 CE DE CA 88
49 45 55 4D 5D 59 41 51  E6 F6 EE FE E8 C8  4C 6C 20
A9 A5 B5 AD BD B9 A1 B1  A2 A6 B6 AE BE  A0 A4 B4 AC BC  4A 46 56 4E 5E  EA
09 05 15 0D 1D 19 01 11  48 08 68 28  2A 26 36 2E 3E  6A 66 76 6E 7E  40 60
E9 E5 F5 ED FD F9 E1 F1  38 F8 78  85 95 8D 9D 99 81 91  86 96 8E  84 94 8C
AA A8 BA 8A 9A 98
""".split())
assert len(DOCUMENTED) == 151


def load_ops(fname):
    ops, cur = [], None
    for raw in open(fname):
        if raw.startswith('#'):
            continue
        line = raw.rstrip()
        if not line:
            continue
        if line[0] in ' \t':
            if line == '\tprefetch();':
                cur[1].extend(['\tprefetch_start();', '\tm_IR = read_sync(m_PC);', '\tprefetch_end();'])
            elif line == '\tprefetch_noirq();':
                cur[1].extend(['\tprefetch_start();', '\tm_IR = read_sync(m_PC);', '\tprefetch_end_noirq();'])
            else:
                cur[1].append(line)
        else:
            cur = (line.strip(), [])
            ops.append(cur)
    return ops


def load_disp(fname):
    states = []
    for raw in open(fname):
        if raw.startswith('#'):
            continue
        states += raw.split()
    assert len(states) == 257, len(states)
    return states


SUBS = [
    (r'\bm_TMP2\b', 'c->tmp2'), (r'\bm_TMP\b', 'c->tmp'), (r'\bm_PC\b', 'c->pc'), (r'\bm_NPC\b', 'c->npc'),
    (r'\bm_SP\b', 'c->sp'), (r'\bm_A\b', 'c->a'), (r'\bm_X\b', 'c->x'), (r'\bm_Y\b', 'c->y'), (r'\bm_P\b', 'c->p'),
    (r'\bm_IR\b', 'c->ir'), (r'\bm_irq_taken\b', 'c->irq_taken'), (r'\bm_nmi_pending\b', 'c->nmi_pending'),
    (r'\bm_inst_state\b', 'c->inst_state'),
    (r'\bstandard_irq_callback\(NMI_LINE, [^)]*\)', 'IACK(M6502_LINE_NMI)'),
    (r'\bstandard_irq_callback\(IRQ_LINE, [^)]*\)', 'IACK(M6502_LINE_IRQ)'),
    (r'\bread_pc\(\)', 'RD_ARG(c->pc)'), (r'\bread_arg\(', 'RD_ARG('), (r'\bread_sync\(', 'RD_SYNC('),
    (r'\bread\(', 'RD('), (r'\bwrite\(', 'WR('),
    (r'\bset_h\(', 'm6502_set_h('), (r'\bset_l\(', 'm6502_set_l('), (r'\bpage_changing\(', 'm6502_page_changing('),
    (r'\bdec_SP\(\)', 'm6502_dec_sp(c)'), (r'\binc_SP\(\)', 'm6502_inc_sp(c)'),
    (r'\bset_nz\(', 'm6502_set_nz(c, '), (r'\bdo_arr\(\)', 'm6502_do_arr(c)'),
    (r'\bdo_(adc|sbc|cmp|bit|asl|lsr|ror|rol|asr)\(', r'm6502_do_\1(c, '),
    (r'\bprefetch_start\(\);', 'PREFETCH_START();'), (r'\bprefetch_end\(\);', 'PREFETCH_END();'),
    (r'\bprefetch_end_noirq\(\);', 'PREFETCH_END_NOIRQ();'),
    (r'\b(u?int(?:8|16|32)_t)\(', r'(\1)('),
    (r'\bF_([NVEBDIZC])\b', r'M6502_F_\1'),
]


def conv(s):
    for a, b in SUBS:
        s = re.sub(a, b, s)
    return s


def is_memory(s):
    return 'read' in s or 'write' in s     # (m6502make.py's identify_line_type)


def dummy(s):
    """a line that only reads, its value thrown away: its address, and whether from the program"""
    m = re.match(r'^\s*read_pc\(\);$', s)
    if m:
        return 'c->pc', True
    m = re.match(r'^\s*read_arg\((.*)\);$', s)
    if m:
        return conv(m.group(1)), True
    m = re.match(r'^\s*read\((.*)\);$', s)
    if m:
        return conv(m.group(1)), False
    return None


def main():
    ops = load_ops(sys.argv[1])
    states = load_disp(sys.argv[2])
    names = [n for n, _ in ops]
    for s in states:
        if s != '.' and s not in names:
            sys.exit('m6502gen: no instruction %s' % s)
    used_doc = set(states[o] for o in range(256) if o in DOCUMENTED) | {states[256]}

    resume, body = [], []
    k = 0
    nop = dict(ops)['nop_imp']
    for name, src in ops + [('undoc_', ['\tUNDOC();'] + nop)]:
        if name not in states and name != 'undoc_':
            continue
        undoc = name not in used_doc
        if name == 'undoc_':
            undoc = None
            body.append('#if M6502_NO_UNDOC')
        elif undoc:
            body.append('#if !M6502_NO_UNDOC')
        body.append('o_%s: {' % name)
        for line in src:
            ind = line[:len(line) - len(line.lstrip())]
            s = line.strip()
            if not s or s.startswith('//'):
                continue
            if is_memory(s):
                d = dummy(line)
                if d:
                    body.append('%s%s(%s);' % (ind, 'DUMMY_ARG' if d[1] else 'DUMMY', d[0]))
                else:
                    body.append(ind + conv(s))
                k += 1
                body.append('%sSTEP(%d)' % (ind, k))
                resume.append(('case %d: goto s_%d;' % (k, k), undoc))
            else:
                body.append(ind + conv(s))
        body.append('\tgoto next_;')
        body.append('}')
        if undoc is not False:
            body.append('#endif')

    out = ['/* Generated by lib/m6502/m6502gen.py from MAME 0.288\'s src/devices/cpu/m6502/om6502.lst */',
           '/* and dm6502.lst. Do not edit. license:BSD-3-Clause, copyright-holders:Olivier Galibert */',
           '/* %d bus cycles with a step after each. */' % k, '']
    out.append('#if defined(M6502_OPS_RESUME)')
    out.append('/* where a stopped instruction carries on (c->inst_substate: 0 none) */')
    out.append('switch (c->inst_substate) {')
    for r, undoc in resume:
        if undoc is None:
            out.extend(['#if M6502_NO_UNDOC', r, '#endif'])
        elif undoc:
            out.extend(['#if !M6502_NO_UNDOC', r, '#endif'])
        else:
            out.append(r)
    out.append('default: break;')
    out.append('}')
    out.append('#elif defined(M6502_OPS_DISPATCH)')
    out.append('/* which instruction an opcode (or the reset, 0xff00) runs */')
    out.append('switch (c->inst_state) {')
    for o in range(256):
        st = states[o]
        if o in DOCUMENTED:
            out.append('case 0x%02x: goto o_%s;' % (o, st))
        else:
            out.append('#if !M6502_NO_UNDOC')
            out.append('case 0x%02x: goto o_%s;' % (o, st))
            out.append('#else')
            out.append('case 0x%02x: goto o_undoc_;' % o)
            out.append('#endif')
    out.append('case 0xff00: goto o_%s;' % states[256])
    out.append('default: goto next_;')
    out.append('}')
    out.append('#elif defined(M6502_OPS_BODY)')
    out.extend(body)
    out.append('#endif')
    with open(sys.argv[3], 'w') as f:
        f.write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
