// license:BSD-3-Clause
// copyright-holders:Nicola Salmoria
//
// lib/namco/proof/board.c -- the proof of lib/namco and lib/mb88 against
// MAME 0.288 (prove.sh): Galaga's and Dig Dug's boards as galaga.cpp
// builds them (Nicola Salmoria), with no picture and no sound, on lib/z80,
// lib/sched (and its screen), lib/namco and lib/er2055. It writes what
// tools/mame-compare's dump.lua writes in MAME with galaga.desc or
// digdug.desc, and the MCUs' instructions as mame-trace.sh's lines. Not for
// the cart. It is also the three-Z80 board a port starts from
// (references/porting.md, "Namco's three-Z80 boards").
//
//   board galaga|digdug ROMDIR OUT [-frames N] [-script FILE] [-idle]
//         [-trace CPU FROM TO]
//
// ROMDIR holds the set's files (unzipped); OUT gets model.dump, and with
// -trace model-trace.txt: CPU's instructions (3 the 51XX, 4 the 54XX or
// 53XX) from frame FROM's end to frame TO's. -idle takes the Z80s' wait
// loops and LDIRs whole (lib/z80's z80_wait_loop_at and z80_idle_wait),
// which must not change the dump. lib/namco takes the 51XX's timer wait
// whole either way (build with -DNAMCO_NO_IDLE for none).
//
// Ported by the Parrot Cart contributors. MAME's license is BSD-3-Clause.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "er2055/er2055.h"
#include "mame_compare.h"
#include "namco/namco.h"
#include "sched/sched.h"
#include "z80/z80.h"

enum { GALAGA, DIGDUG };
static int game;
static uint8_t rom_cpu[3][0x4000], rom51[0x400], rom5x[0x400];
static uint8_t vram[0x800], ram1[0x400], ram2[0x400], ram3[0x400];
static uint8_t zero_page[256], sink_page[256];   // unmapped reads 0; ROM and unmapped writes dropped
static uint8_t in0 = 0xff, in1 = 0xff, dswa, dswb;
static er2055_t earom;
static uint32_t frames, watchdog_fired;

enum { D_MAIN, D_SUB, D_SUB2, D_51, D_5X, D_N };   // MAME's device order (D_5X: the 54XX, or Dig Dug's 53XX)
enum { L_MAIN_IRQ, L_MAIN_NMI, L_SUB_IRQ, L_SUB_RESET, L_SUB2_RESET, L_SUB2_NMI, L_51, L_5X = L_51 + NAMCO_LINES,
       L_N = L_5X + NAMCO_LINES };

static uint8_t b_rd(int cpu, uint16_t a);
static void b_wr(int cpu, uint16_t a, uint8_t d);
static int b_irq_vector(int cpu);
static void z80_trace_line(int cpu);
static void b_idle(int cpu, uint16_t pc);

#define Z80_CPUS 3
#define Z80_RD(cpu, a) b_rd(cpu, a)
#define Z80_WR(cpu, a, d) b_wr(cpu, a, d)
#define Z80_IRQ_VECTOR(cpu) b_irq_vector(cpu)
#define Z80_TRACE(cpu) z80_trace_line(cpu)
static uint8_t idle_lo[256];            // the wait loops' PCs' low bytes, a bit a CPU
#define Z80_IDLE_IF(cpu, pc) (idle_lo[(pc) & 0xff] >> (cpu) & 1)
#define Z80_IDLE(cpu, pc) b_idle(cpu, pc)
#include "z80/z80.c"

#define SCHED_CPUS D_N
#define SCHED_LINES L_N
#define SCHED_TIMERS 40
#define SCHED_RUN(d, n) ((d) < 3 ? z80_run((d), (n)) : namco_run((d), (n)))
#define SCHED_ABORT(d) do { if ((d) < 3) z80_abort(d); else namco_abort(d); } while (0)
#define SCHED_DONE(d) ((d) < 3 ? z80_done(d) : namco_done(d))
#define SCHED_RESET(d) do { if ((d) < 3) z80_reset(d); else namco_reset_cpu(d); } while (0)
#include "sched/sched.c"

// ---- the wait loops (-idle) ------------------------------------------------------------------
// Each found in the ROM by z80_wait_loop_at, so another set's code
// elsewhere gets none: the CPU, the loop's first instruction.
#define LOOPS_MAX 16
static struct { uint8_t cpu; uint16_t at; z80_wait_t w; } loops[LOOPS_MAX];
static int nloops;
uint32_t idle_turns;
static void loop_add(int cpu, uint16_t at) {
    if (nloops == LOOPS_MAX || !z80_wait_loop_at(rom_cpu[cpu] + at, 8, at, &loops[nloops].w)) return;
    loops[nloops].cpu = (uint8_t)cpu;
    loops[nloops].at = at;
    idle_lo[at & 0xff] |= (uint8_t)(1 << cpu);
    nloops++;
}
static void b_idle(int cpu, uint16_t pc) {
    for (int i = 0; i < nloops; i++)
        if (loops[i].cpu == cpu && loops[i].at == pc) {
            idle_turns += (uint32_t)z80_idle_wait(cpu, &loops[i].w);
            return;
        }
}
static void idle_init(void) {
    nloops = 0;
    memset(idle_lo, 0, sizeof idle_lo);
    static const struct { uint8_t game, cpu; uint16_t at; } at[] = {
        // Galaga (the plugin's, src/gg.c): the main CPU's waits for the
        // VBLANK's count (038d LD A,(nn) / DEC A / JR Z) and its timers
        // (LD A,(HL) / AND A / JR NZ), the sub CPU's LD SP / JP (its work
        // is all in its IRQ) and the sound CPU's JR $ (all in its NMI), the
        // two LD A,(DE) waits at power on, and the sprite RAM's LDIRs
        {GALAGA, 0, 0x038d}, {GALAGA, 0, 0x0540}, {GALAGA, 0, 0x1337}, {GALAGA, 0, 0x0414}, {GALAGA, 1, 0x05b1},
        {GALAGA, 2, 0x00b9}, {GALAGA, 1, 0x0596}, {GALAGA, 2, 0x00a4}, {GALAGA, 0, 0x0836}, {GALAGA, 0, 0x0840},
        {GALAGA, 0, 0x084a}, {GALAGA, 1, 0x05cd}, {GALAGA, 1, 0x05d7}, {GALAGA, 1, 0x05e1},
        // Dig Dug: the sound CPU's LD SP / JR (all in its NMI), the main
        // CPU's two 128-byte LDIRs each frame
        {DIGDUG, 2, 0x00b0}, {DIGDUG, 0, 0x029f}, {DIGDUG, 0, 0x02a8},
    };
    for (size_t i = 0; i < sizeof at / sizeof at[0]; i++)
        if (at[i].game == game) loop_add(at[i].cpu, at[i].at);
}

// ---- the board's state ---------------------------------------------------------------------
static uint8_t misc_q, video_q;         // the two LS259s' outputs
static bool main_irq_mask, sub_irq_mask, sub2_nmi_mask;
static uint8_t wd_counter;              // Galaga's watchdog: 8 VBLANKs
static int tm_snd, tm_cpu3, tm_wd;
static sched_screen_t screen;

static void misc_out(int bit, int state) {
    switch (bit) {
    case 0:                             // irq1_clear_w
        main_irq_mask = state;
        if (!state) sched_set_input(L_MAIN_IRQ, SCHED_CLEAR_LINE);
        break;
    case 1:                             // irq2_clear_w
        sub_irq_mask = state;
        if (!state) sched_set_input(L_SUB_IRQ, SCHED_CLEAR_LINE);
        break;
    case 2:                             // nmion_w
        sub2_nmi_mask = !state;
        break;
    case 3:                             // RESET: the sub CPUs (inverted) and the custom chips
        sched_set_input(L_SUB_RESET, state ? SCHED_CLEAR_LINE : SCHED_ASSERT_LINE);
        sched_set_input(L_SUB2_RESET, state ? SCHED_CLEAR_LINE : SCHED_ASSERT_LINE);
        namco51_reset_w(state);
        if (game == GALAGA) namco54_reset_w(state);
        else namco53_reset_w(state);
        break;
    default:                            // Dig Dug's Q5-Q7: the 53XX's mode, read through K
        break;
    }
}
static void misc_write(int bit, int d) {   // write_d0: a callback when the bit changes
    if (((misc_q >> bit) & 1) == d) return;
    misc_q = (uint8_t)((misc_q & ~(1u << bit)) | ((unsigned)d << bit));
    misc_out(bit, d);
}
static uint8_t n53_k(void) {            // MOD 2-0 = K3-K1, from the misc latch's Q7-Q5
    return (uint8_t)(((misc_q >> 7) & 1) << 3 | ((misc_q >> 6) & 1) << 2 | ((misc_q >> 5) & 1) << 1);
}
static uint8_t n51_in(int n) { return (uint8_t)(n == 0 ? in0 & 15 : n == 1 ? in0 >> 4 : n == 2 ? in1 & 15 : in1 >> 4); }
static uint8_t n53_in(int n) { return (uint8_t)(n == 0 ? dswa & 15 : n == 1 ? dswa >> 4 : n == 2 ? dswb & 15 : dswb >> 4); }

static void set_main_irq(int s) { z80_set_irq(0, s); }
static void set_main_nmi(int s) { z80_set_nmi(0, s); }
static void set_sub_irq(int s) { z80_set_irq(1, s); }
static void set_sub2_nmi(int s) { z80_set_nmi(2, s); }
static int b_irq_vector(int cpu) {
    if (cpu == 0) return sched_irq_ack(L_MAIN_IRQ);
    if (cpu == 1) return sched_irq_ack(L_SUB_IRQ);
    return 0xff;
}

// ---- the bus: the same map for all three CPUs, but for 0000-3fff -----------------------------
static uint8_t b_rd(int cpu, uint16_t a) {
    (void)cpu;
    if (game == GALAGA && a >= 0x6800 && a <= 0x6807) {   // bosco_dsw_r
        const int n = a & 7;
        return (uint8_t)(((dswb >> n) & 1) | (((dswa >> n) & 1) << 1));
    }
    if (a >= 0x7000 && a <= 0x70ff) return namco06_data_r(0);
    if (a == 0x7100) return namco06_ctrl_r(0);
    if (game == DIGDUG && a >= 0xb800 && a <= 0xb83f) return er2055_data(&earom);
    return 0;
}
static void b_wr(int cpu, uint16_t a, uint8_t d) {
    (void)cpu;
    if (a >= 0x6820 && a <= 0x6827) misc_write(a & 7, d & 1);
    else if (a == 0x6830) {             // the watchdog's reset_w
        if (game == GALAGA) wd_counter = 8;
        else sched_timer_adjust(tm_wd, SCHED_SEC * 3, 0, SCHED_NEVER);   // no count given: 3 s
    } else if (a >= 0x7000 && a <= 0x70ff) namco06_data_w(0, d);
    else if (a == 0x7100) namco06_ctrl_w(0, d);
    else if (a >= 0xa000 && a <= 0xa007) {
        const int bit = a & 7;          // the video latch: the picture's (a port reads it at VBLANK)
        video_q = (uint8_t)((video_q & ~(1u << bit)) | ((unsigned)(d & 1) << bit));
    } else if (game == DIGDUG && a >= 0xb800 && a <= 0xb83f) {
        er2055_set_address(&earom, (uint8_t)(a & 0x3f));
        er2055_set_data(&earom, d);
    } else if (game == DIGDUG && a == 0xb840) {   // CK = DB0, C1 = /DB1, C2 = DB2, CS1 = DB3, /CS2 = GND
        er2055_set_control(&earom, (d >> 3) & 1, 1, !((d >> 1) & 1), (d >> 2) & 1);
        er2055_set_clk(&earom, d & 1);
    }
    // 6800-681f, the WSG: no sound here
}

// ---- the timers ----------------------------------------------------------------------------
static void tm_snd_cb(int param) { (void)param; }   // the sound manager's 50 Hz update: it ends slices
static void tm_wd_cb(int param) {
    (void)param;
    watchdog_fired++;                   // MAME would reset the machine
}
static void tm_cpu3_cb(int scanline) {  // cpu3_interrupt_callback
    if (sub2_nmi_mask) {                // pulse_input_line(NMI, attotime::zero)
        sched_set_input(L_SUB2_NMI, SCHED_ASSERT_LINE);
        sched_set_input(L_SUB2_NMI, SCHED_CLEAR_LINE);
    }
    scanline += 128;
    if (scanline >= 272) scanline = 64;
    sched_timer_adjust(tm_cpu3, sched_screen_until(&screen, scanline, 0), scanline, SCHED_NEVER);
}
static void on_frame(void);             // frame_update: where MAME's frame_done (and dump.lua) runs
static void on_vblank(int state) {
    if (state) {
        if (game == GALAGA && --wd_counter == 0) {   // the watchdog's VBLANK callback comes first
            watchdog_fired++;
            wd_counter = 8;
        }
        if (main_irq_mask) sched_set_input(L_MAIN_IRQ, SCHED_ASSERT_LINE);   // vblank_irq
        if (sub_irq_mask) sched_set_input(L_SUB_IRQ, SCHED_ASSERT_LINE);
    }
    namco51_vblank(state);
}

// ---- power on --------------------------------------------------------------------------------
static void board_init(void) {
    sched_init();
    for (int c = 0; c < 3; c++) {
        for (int p = 0; p < 256; p++) {
            z80_rd_page[c][p] = zero_page;
            z80_wr_page[c][p] = sink_page;
        }
        for (int p = 0; p < 0x40; p++) z80_rd_page[c][p] = rom_cpu[c] + (p << 8);
        z80_rd_page[c][0x68] = z80_wr_page[c][0x68] = NULL;
        z80_rd_page[c][0x70] = z80_wr_page[c][0x70] = NULL;
        z80_rd_page[c][0x71] = z80_wr_page[c][0x71] = NULL;
        z80_wr_page[c][0xa0] = NULL;
        if (game == DIGDUG) z80_rd_page[c][0xb8] = z80_wr_page[c][0xb8] = NULL;
        for (int p = 0; p < 8; p++) z80_rd_page[c][0x80 + p] = z80_wr_page[c][0x80 + p] = vram + (p << 8);
        for (int p = 0; p < 4; p++) {
            z80_rd_page[c][0x88 + p] = z80_wr_page[c][0x88 + p] = ram1 + (p << 8);
            z80_rd_page[c][0x90 + p] = z80_wr_page[c][0x90 + p] = ram2 + (p << 8);
            z80_rd_page[c][0x98 + p] = z80_wr_page[c][0x98 + p] = ram3 + (p << 8);
        }
        z80_start(c);
        sched_cpu(c, 18432000 / 6, 1, 1);
    }
    sched_max_quantum(SCHED_HZ(6000));
    sched_line(L_MAIN_IRQ, D_MAIN, SCHED_LINE_NORMAL, 0xff, set_main_irq);
    sched_line(L_MAIN_NMI, D_MAIN, SCHED_LINE_NORMAL, 0xff, set_main_nmi);
    sched_line(L_SUB_IRQ, D_SUB, SCHED_LINE_NORMAL, 0xff, set_sub_irq);
    sched_line(L_SUB_RESET, D_SUB, SCHED_LINE_RESET, 0, NULL);
    sched_line(L_SUB2_RESET, D_SUB2, SCHED_LINE_RESET, 0, NULL);
    sched_line(L_SUB2_NMI, D_SUB2, SCHED_LINE_NORMAL, 0xff, set_sub2_nmi);

    // the timers in the order MAME sets them: the sound manager's, then the
    // screen's (device_start), then the rest as the board runs
    tm_snd = sched_timer_alloc(tm_snd_cb);
    sched_timer_adjust(tm_snd, SCHED_HZ(50), 0, SCHED_HZ(50));
    sched_screen_raw(&screen, 18432000 / 3, 384, 0, 288, 264, 0, 224);
    sched_screen_start(&screen, on_frame, on_vblank);

    // the custom chips: the 51XX on channel 0; the 54XX on 3 (Galaga) or
    // the 53XX on 1 (Dig Dug)
    namco_cfg_t c51 = {.rom = rom51, .cpu = D_51, .line = L_51, .clock = 18432000 / 12, .in = n51_in};
    namco51_init(&c51);
    namco_cfg_t c5x = {.rom = rom5x, .cpu = D_5X, .line = L_5X, .clock = 18432000 / 12};
    if (game == GALAGA) namco54_init(&c5x);
    else {
        c5x.in = n53_in;
        c5x.k = n53_k;
        namco53_init(&c5x);
    }
    namco06_init(0, 18432000 / 6 / 64, D_MAIN, L_MAIN_NMI);
    namco06_wire(0, 0, &namco51_chan);
    if (game == GALAGA) namco06_wire(0, 3, &namco54_chan);
    else namco06_wire(0, 1, &namco53_chan);
    tm_cpu3 = sched_timer_alloc(tm_cpu3_cb);
    tm_wd = sched_timer_alloc(tm_wd_cb);
    if (game == DIGDUG) {               // machine_start: earom_control_w(0)
        er2055_init(&earom, NULL);
        er2055_set_control(&earom, 0, 1, 1, 0);
        er2055_set_clk(&earom, 0);
    }

    // the machine's reset, in device order: the CPUs, the misc latch (each
    // output from 1 to 0: masks off, sub2's NMI on, the rest held in
    // RESET), the 06XX, the video latch, the watchdog, then machine_reset
    for (int d = 0; d < D_N; d++) {
        sched_reset_cpu(d);
        SCHED_RESET(d);
    }
    misc_q = 0xff;
    for (int b = 0; b < 8; b++) {
        misc_q &= (uint8_t)~(1u << b);
        misc_out(b, 0);
    }
    namco06_reset(0);
    video_q = 0;
    wd_counter = 8;
    sched_timer_adjust(tm_wd, SCHED_NEVER, 0, SCHED_NEVER);
    sched_timer_adjust(tm_cpu3, sched_screen_until(&screen, 64, 0), 64, SCHED_NEVER);
    idle_init();
}

// ---- the traces ------------------------------------------------------------------------------
static FILE *trf;
static int trace_cpu = -1;
static uint32_t trace_from, trace_to;
static bool tracing(int cpu) { return trf && cpu == trace_cpu && frames >= trace_from && frames < trace_to; }
static void z80_trace_line(int cpu) {   // mame-trace.sh's registers, then the PC
    if (!tracing(cpu)) return;
    z80_regs_t r;
    z80_regs(cpu, &r);
    fprintf(trf, "SP=%04X AF=%04X BC=%04X DE=%04X HL=%04X IX=%04X IY=%04X %04X\n", r.sp, r.af, r.bc, r.de, r.hl, r.ix, r.iy,
            r.pc);
}
static void mcu_trace_line(int d, const mb88_t *m) {
    if (!tracing(d)) return;
    fprintf(trf, "PA=%02X A=%02X X=%02X Y=%02X PIO=%02X TH=%02X TL=%02X %03X\n", m->PA, m->A, m->X, m->Y, m->pio, m->TH, m->TL,
            mb88_pc(m));
}

// ---- the ROMs --------------------------------------------------------------------------------
static int load(const char *dir, const char *name, uint8_t *to, size_t n) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f || fread(to, 1, n, f) != n) {
        fprintf(stderr, "board: can't read %zu bytes of %s\n", n, path);
        if (f) fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}
static int load_set(const char *dir) {
    int bad = 0;
    if (game == GALAGA) {
        static const char *main_roms[4] = {"gg1_1b.3p", "gg1_2b.3m", "gg1_3.2m", "gg1_4b.2l"};
        for (int i = 0; i < 4; i++) bad |= load(dir, main_roms[i], rom_cpu[0] + 0x1000 * i, 0x1000);
        bad |= load(dir, "gg1_5b.3f", rom_cpu[1], 0x1000);
        bad |= load(dir, "gg1_7b.2c", rom_cpu[2], 0x1000);
        bad |= load(dir, "54xx.bin", rom5x, 0x400);
    } else {
        static const char *main_roms[4] = {"dd1a.1", "dd1a.2", "dd1a.3", "dd1a.4"};
        for (int i = 0; i < 4; i++) bad |= load(dir, main_roms[i], rom_cpu[0] + 0x1000 * i, 0x1000);
        bad |= load(dir, "dd1a.5", rom_cpu[1], 0x1000);
        bad |= load(dir, "dd1a.6", rom_cpu[1] + 0x1000, 0x1000);
        bad |= load(dir, "dd1.7", rom_cpu[2], 0x1000);
        bad |= load(dir, "53xx.bin", rom5x, 0x400);
    }
    bad |= load(dir, "51xx.bin", rom51, 0x400);
    return bad;
}

// ---- the dump: the description's parts in its order ------------------------------------------
static void dump_z80(FILE *f, int cpu) {
    z80_regs_t r;
    z80_regs(cpu, &r);
    const uint16_t v[8] = {r.pc, r.sp, r.af, r.bc, r.de, r.hl, r.ix, r.iy};
    for (int i = 0; i < 8; i++) mc_u16(f, v[i]);
}
static void dump_mcu(FILE *f, int d) {
    const mb88_t *m = namco_mcu(d);
    const uint8_t v[8] = {m->PC, m->PA, m->A, m->X, m->Y, m->pio, m->TH, m->TL};
    for (int i = 0; i < 8; i++) mc_u8(f, v[i]);
    mc_bytes(f, m->ram, 0x40);
}
static void dump_frame(FILE *f, uint32_t n) {
    mc_begin(f, "NMFR", n);
    mc_bytes(f, vram, sizeof vram);
    mc_bytes(f, ram1, sizeof ram1);
    mc_bytes(f, ram2, sizeof ram2);
    mc_bytes(f, ram3, sizeof ram3);
    for (int c = 0; c < 3; c++) dump_z80(f, c);
    dump_mcu(f, D_51);
    dump_mcu(f, D_5X);
    mc_u8(f, namco06_control(0));
    mc_u8(f, namco51_port_o());
    mc_u8(f, namco51_rw_state());
    if (game == GALAGA) mc_u8(f, namco54_cmd());
    else {
        mc_u8(f, namco53_port_o());
        mc_bytes(f, earom.rom, sizeof earom.rom);
        mc_u8(f, earom.control);
        mc_u8(f, earom.address);
        mc_u8(f, earom.data);
    }
}

// the script's names (the descriptions' input lines): pressed = 1
static unsigned held0, held1;
static void apply(const char *name, unsigned v) {
    if (!strcmp(name, "coin")) held1 = mc_apply(held1, 0x10, v);
    else if (!strcmp(name, "start")) held1 = mc_apply(held1, 0x0c, v);
    else if (!strcmp(name, "fire")) held1 = mc_apply(held1, 0x01, v);
    else if (!strcmp(name, "stick")) held0 = mc_apply(held0, 0x0f, v);
    else if (!strcmp(name, ":IN0")) held0 = v;
    else if (!strcmp(name, ":IN1")) held1 = v;
    else fprintf(stderr, "board: input %s?\n", name);
    in0 = (uint8_t)~held0;
    in1 = (uint8_t)~held1;
}

// frame_done, before the VBLANK's callbacks: the record, then this frame's
// inputs (the game sees them from the next frame)
static FILE *dump;
static mc_script_t script;
static void on_frame(void) {
    frames++;
    if (dump) dump_frame(dump, frames);
    for (int i = 0; i < script.n; i++)  // (in the file's order: dump.lua's)
        if (script.ev[i].frame == frames) apply(script.ev[i].name, script.ev[i].value);
}

int main(int argc, char **argv) {
    if (argc < 4 || (strcmp(argv[1], "galaga") && strcmp(argv[1], "digdug"))) {
        fprintf(stderr, "usage: board galaga|digdug ROMDIR OUT [-frames N] [-script FILE] [-idle] [-trace CPU FROM TO]\n");
        return 2;
    }
    game = strcmp(argv[1], "galaga") ? DIGDUG : GALAGA;
    const char *dir = argv[2], *out = argv[3], *script_path = NULL;
    uint32_t nframes = 3600;
    int idle = 0;
    for (int i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "-frames") && i + 1 < argc) nframes = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-script") && i + 1 < argc) script_path = argv[++i];
        else if (!strcmp(argv[i], "-idle")) idle = 1;
        else if (!strcmp(argv[i], "-trace") && i + 3 < argc) {
            trace_cpu = atoi(argv[++i]);
            trace_from = (uint32_t)atoi(argv[++i]);
            trace_to = (uint32_t)atoi(argv[++i]);
        } else {
            fprintf(stderr, "board: %s?\n", argv[i]);
            return 2;
        }
    }
    if (load_set(dir)) return 1;
    // MAME's default DIP switches (galaga.cpp's INPUT_PORTS)
    if (game == GALAGA) dswa = 0xf7, dswb = 0x97;
    else dswa = 0x99, dswb = 0x24;
    if (mc_script_load(script_path, &script) != 0) {
        perror(script_path);
        return 1;
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/model.dump", out);
    dump = fopen(path, "wb");
    if (!dump) {
        perror(path);
        return 1;
    }
    if (trace_cpu >= 0) {
        snprintf(path, sizeof path, "%s/model-trace.txt", out);
        trf = fopen(path, "w");
        if (!trf) {
            perror(path);
            return 1;
        }
    }
    namco_trace = mcu_trace_line;
    board_init();
    if (!idle) {                        // (board_init found the loops; -idle keeps them)
        nloops = 0;
        memset(idle_lo, 0, sizeof idle_lo);
    }
    while (frames < nframes) sched_timeslice();
    fclose(dump);
    if (trf) fclose(trf);
    fprintf(stderr, "board %s: %u frames; watchdog %u; Z80 loops %d, turns taken %u; 51XX turns taken %u\n", argv[1], (unsigned)frames,
            (unsigned)watchdog_fired, nloops, (unsigned)idle_turns, (unsigned)namco_idle_turns);
    if (getenv("BOARD_DEBUG"))
        for (int d = 0; d < D_N; d++) {
            z80_regs_t r = {0};
            if (d < 3) z80_regs(d, &r);
            fprintf(stderr, "  CPU %d: %llu cycles, PC %04X\n", d, (unsigned long long)sched_total_cycles(d),
                    d < 3 ? r.pc : mb88_pc(namco_mcu(d)));
        }
    return 0;
}
