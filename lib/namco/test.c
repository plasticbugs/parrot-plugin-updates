// license:BSD-3-Clause
// copyright-holders:Mike Harris, Aaron Giles
//
// lib/namco/test.c -- a smoke test of lib/namco on lib/sched: the 06XX's
// timer, NMI, chip selects, R/W line and bus, against the times MAME's
// namco06.cpp gives, and each MCU's pins with a small hand-made program (no
// ROM bytes from anywhere). The proof against MAME with the chips' real
// programs is proof/prove.sh (README.md). Exits 1 on a failure.
//
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ilib lib/namco/test.c lib/namco/namco.c -o /tmp/namcotest && /tmp/namcotest
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "namco/namco.h"
#include "sched/sched.h"

enum { D_MAIN, D_51, D_53, D_54, D_N };
enum { L_NMI, L_RESET, L_51, L_53 = L_51 + NAMCO_LINES, L_54 = L_53 + NAMCO_LINES, L_N = L_54 + NAMCO_LINES };

static int toy_run(int n) { return n; }  // a main CPU that only takes time
#define SCHED_CPUS D_N
#define SCHED_LINES L_N
#define SCHED_TIMERS 32
#define SCHED_RUN(d, n) ((d) == D_MAIN ? toy_run(n) : namco_run((d), (n)))
#define SCHED_ABORT(d) do { if ((d) != D_MAIN) namco_abort(d); } while (0)
#define SCHED_DONE(d) ((d) == D_MAIN ? 0 : namco_done(d))
#define SCHED_RESET(d) do { if ((d) != D_MAIN) namco_reset_cpu(d); } while (0)
#include "sched/sched.c"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- what the pins saw ---------------------------------------------------------------------
typedef struct { sched_time_t t; char what; int v; } ev_t;
static ev_t evs[256];
static int nev;
static void log_ev(char what, int v) {
    if (nev < 256) evs[nev++] = (ev_t){sched_now(), what, v};
}
static int count(char what, int v) {
    int n = 0;
    for (int i = 0; i < nev; i++) n += evs[i].what == what && (v < 0 || evs[i].v == v);
    return n;
}
static const ev_t *nth(char what, int k) {     // the k-th event of a kind
    for (int i = 0; i < nev; i++)
        if (evs[i].what == what && k-- == 0) return &evs[i];
    return NULL;
}

static void nmi(int s) { log_ev('N', s); }
static void cs0(int s) { log_ev('0', s); }
static void cs1(int s) { log_ev('1', s); }
static void rw0(int s) { log_ev('r', s); }
static uint8_t rd0(void) { return 0x5c; }
static uint8_t rd1(void) { return 0x3f; }
static void wr0(uint8_t d) { log_ev('w', d); }
static const namco06_chan_t ch0 = {cs0, rw0, rd0, wr0}, ch1 = {cs1, NULL, rd1, NULL};

// ---- the MCUs' programs and pins -----------------------------------------------------------
// 51XX: inK, outP (K out: R/W << 3 | O & 7), lyi 0, inR, rstc, outO (O's low half = input 0), jmp 0
static uint8_t rom51[0x400] = {0x12, 0x02, 0x80, 0x13, 0x23, 0x01, 0xc0};
// 53XX: inK, outP, lyi 2, inR, rstc, outO (O = input 2), jmp 0
static uint8_t rom53[0x400] = {0x12, 0x02, 0x82, 0x13, 0x23, 0x01, 0xc0};
// 54XX: inK, rstc, outO (sound 0 = the command's high nibble), lyi 0, inR, setc,
// outO (sound 1 = its low nibble), lyi 1, outR (sound 2 = the same), jmp 0
static uint8_t rom54[0x400] = {0x12, 0x23, 0x01, 0x80, 0x13, 0x21, 0x01, 0x81, 0x03, 0xc0};
static uint8_t ins[4] = {5, 0, 3, 0}, k53 = 0xa;
static uint8_t in_n(int n) { return ins[n & 3]; }
static uint8_t k_53(void) { return k53; }
static int last_out51 = -1, last_out53 = -1, snd[3] = {-1, -1, -1};
static void out51(uint8_t d) { last_out51 = d; }
static void out53(uint8_t d) { last_out53 = d; }
static void sound54(int ch, uint8_t v) { snd[ch] = v; }

// a board always has a timer running (MAME's screen, here a 1 kHz one),
// which ends the timeslices
static void tick(int param) { (void)param; }
static void run_for(sched_time_t t) {
    const sched_time_t end = sched_base() + t;   // (runs here are under a second: no new epoch)
    while (sched_base() < end) sched_timeslice();
}

int main(void) {
    sched_init();
    sched_cpu(D_MAIN, 3072000, 1, 1);
    sched_line(L_NMI, D_MAIN, SCHED_LINE_NORMAL, 0xff, nmi);
    sched_line(L_RESET, D_MAIN, SCHED_LINE_RESET, 0, NULL);
    namco_cfg_t c51 = {.rom = rom51, .cpu = D_51, .line = L_51, .clock = 1536000, .in = in_n, .out = out51};
    namco_cfg_t c53 = {.rom = rom53, .cpu = D_53, .line = L_53, .clock = 1536000, .in = in_n, .k = k_53, .out = out53};
    namco_cfg_t c54 = {.rom = rom54, .cpu = D_54, .line = L_54, .clock = 1536000, .sound = sound54};
    namco51_init(&c51);
    namco53_init(&c53);
    namco54_init(&c54);
    namco06_init(0, 48000, D_MAIN, L_NMI);
    namco06_wire(0, 0, &ch0);
    namco06_wire(0, 1, &ch1);
    const int keep = sched_timer_alloc(tick);
    sched_timer_adjust(keep, SCHED_HZ(1000), 0, SCHED_HZ(1000));
    for (int d = 0; d < D_N; d++) {     // the machine's reset
        sched_reset_cpu(d);
        if (namco_is_cpu(d)) namco_reset_cpu(d);
    }
    namco06_reset(0);
    namco51_reset_w(0);                 // the board's latch holds the chips in RESET
    namco53_reset_w(0);
    namco54_reset_w(0);
    CHECK(namco_is_cpu(D_51) && namco_is_cpu(D_54) && !namco_is_cpu(D_MAIN), "namco_is_cpu");

    // ---- the 06XX: a read of channel 0 at 750 Hz (control D1: divider 6, read, channel 0)
    run_for(SCHED_USEC(1010));
    const sched_time_t t0 = sched_now();
    namco06_ctrl_w(0, 0xd1);
    run_for(SCHED_MSEC(10));
    // The first edge is the 48 kHz clock's next tick, then one every
    // from_hz(750) / 2, which attotime's division rounds up.
    const sched_time_t e1 = (sched_time_t)(sched_ticks(t0, 48000) + 1) * SCHED_HZ(48000), p = 666666666666667;
    CHECK(namco06_control(0) == 0xd1 && namco06_ctrl_r(0) == 0xd1, "control %02X", namco06_control(0));
    for (int i = 0; i < 12; i++) {      // chip select 0 high on the falling edges, 1 never
        const ev_t *e = nth('0', i), *f = nth('1', i);
        CHECK(e && e->t == e1 + i * p && e->v == !(i & 1), "chip select 0, edge %d: %d at %" PRId64 ", want %d at %" PRId64, i,
              e ? e->v : -1, e ? e->t : 0, !(i & 1), e1 + i * p);
        CHECK(f && f->t == e1 + i * p && f->v == 0, "chip select 1, edge %d: %d", i, f ? f->v : -1);
    }
    CHECK(count('r', 1) >= 6 && count('r', 0) == 0 && nth('r', 0)->t == e1, "R/W: %d reads, %d writes", count('r', 1),
          count('r', 0));
    // the NMI: cleared at the control write, the first falling edge's
    // suppressed (to give the chip a cycle), then on at each falling edge
    CHECK(nth('N', 0) && nth('N', 0)->t == t0 && nth('N', 0)->v == 0, "NMI not cleared at the control write");
    CHECK(count('N', 1) >= 6, "%d NMIs in 10 ms, want 7", count('N', 1));
    for (int i = 1, k = 0; i < count('N', -1); i++, k++) {
        const ev_t *e = nth('N', i);
        CHECK(e->t == e1 + k * p && e->v == (k >= 2 && !(k & 1)), "NMI %d: %d at %" PRId64 ", want %d at %" PRId64, k, e->v,
              e->t, (k >= 2 && !(k & 1)), e1 + k * p);
    }
    CHECK(namco06_data_r(0) == 0x5c, "data from channel 0: %02X", namco06_data_r(0));
    namco06_ctrl_w(0, 0xd3);            // both channels: their reads ANDed
    run_for(SCHED_USEC(10));
    CHECK(namco06_data_r(0) == (0x5c & 0x3f), "data from both: %02X", namco06_data_r(0));

    // writes: through a synchronize, and none in read mode
    nev = 0;
    namco06_data_w(0, 0x33);            // still in read mode when it lands: dropped
    namco06_ctrl_w(0, 0xc1);
    namco06_data_w(0, 0x5a);
    run_for(SCHED_MSEC(2));
    CHECK(count('w', -1) == 1 && nth('w', 0)->v == 0x5a, "writes: %d, the first %02X", count('w', -1),
          count('w', -1) ? nth('w', 0)->v : 0);
    CHECK(namco06_data_r(0) == 0, "a read in write mode: %02X", namco06_data_r(0));
    CHECK(count('r', 0) >= 1 && count('r', 1) == 0, "R/W in write mode: %d writes, %d reads", count('r', 0), count('r', 1));

    // divider 0: the timer stops, the chip selects and the NMI go low, R/W stays
    namco06_ctrl_w(0, 0x10);
    run_for(SCHED_USEC(10));
    nev = 0;
    run_for(SCHED_MSEC(10));
    CHECK(nev == 0, "%d events after the timer stopped", nev);

    // no NMI while the main CPU is held in RESET
    sched_set_input(L_RESET, SCHED_ASSERT_LINE);
    run_for(SCHED_USEC(10));
    namco06_ctrl_w(0, 0xc1);
    run_for(SCHED_MSEC(10));
    CHECK(count('N', -1) == 0 && count('0', 1) > 0, "NMI in RESET: %d", count('N', -1));
    namco06_ctrl_w(0, 0x00);
    sched_set_input(L_RESET, SCHED_CLEAR_LINE);
    run_for(SCHED_USEC(10));

    // ---- the MCUs let go, running their programs
    CHECK(sched_suspended(D_51, SCHED_SUSPEND_RESET) && namco_mcu(D_51)->total == 0, "51XX ran in RESET");
    namco51_write(0x0b);                // the 06XX's write to the 51XX: into its O latch, through a synchronize
    CHECK(namco51_port_o() == 0, "51XX: the write landed at once");
    run_for(SCHED_USEC(10));
    CHECK(namco51_port_o() == 0x0b, "51XX: O %02X after a write of 0B", namco51_port_o());
    namco51_reset_w(1);
    namco53_reset_w(1);
    namco54_reset_w(1);
    run_for(SCHED_MSEC(1));
    CHECK(namco51_port_o() == 5 && namco51_read() == 5, "51XX: O %02X, want input 0 (5)", namco51_port_o());
    CHECK(last_out51 == 5, "51XX: P %d, want K = O & 7 (5)", last_out51);
    namco51_rw(1);                      // R/W through a synchronize, into K's bit 3
    ins[0] = 6;
    run_for(SCHED_MSEC(1));
    CHECK(namco51_rw_state() == 1 && last_out51 == (8 | 6) && namco51_read() == 6, "51XX: R/W %d, P %d, O %02X",
          namco51_rw_state(), last_out51, namco51_read());
    CHECK(namco53_port_o() == 3 && namco53_read() == 3 && last_out53 == 0xa,
          "53XX: O %02X (want input 2, 3), P %d (want K, 10)", namco53_port_o(), last_out53);
    namco54_write(0x7c);                // through a synchronize: K the command's high nibble, R0 its low
    run_for(SCHED_MSEC(1));
    CHECK(namco54_cmd() == 0x7c && snd[0] == 7 && snd[1] == 0xc && snd[2] == 0xc, "54XX: command %02X, sound %d %d %d",
          namco54_cmd(), snd[0], snd[1], snd[2]);

    // the pins: chip select is the IRQ pin, VBLANK the TC pin inverted
    namco51_chip_select(1);
    namco51_vblank(1);
    run_for(SCHED_USEC(100));
    CHECK(namco_mcu(D_51)->if_ == 1 && namco_mcu(D_51)->ctr == 0, "51XX: IRQ pin %d, TC %d", namco_mcu(D_51)->if_,
          namco_mcu(D_51)->ctr);
    namco51_chip_select(0);
    namco51_vblank(0);
    run_for(SCHED_USEC(100));
    CHECK(namco_mcu(D_51)->if_ == 0 && namco_mcu(D_51)->ctr == 1, "51XX: IRQ pin %d, TC %d", namco_mcu(D_51)->if_,
          namco_mcu(D_51)->ctr);

    // RESET held: the chip stops; let go, it starts again from 0
    namco53_reset_w(0);
    run_for(SCHED_USEC(100));
    const uint64_t held = sched_total_cycles(D_53);
    CHECK(sched_suspended(D_53, SCHED_SUSPEND_RESET), "53XX not held in RESET");
    namco53_reset_w(1);
    run_for(SCHED_USEC(20));
    CHECK(!sched_suspended(D_53, SCHED_SUSPEND_RESET) && sched_total_cycles(D_53) < held,
          "53XX after RESET: %" PRIu64 " cycles, %" PRIu64 " before", sched_total_cycles(D_53), held);

    if (fails) return 1;
    printf("lib/namco: ok\n");
    return 0;
}
