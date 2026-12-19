// test.c -- lib/sched's smoke test: two toy CPUs with MAME's execute_run
// semantics (instructions of one cycle; A at 1 MHz, B at 2 MHz), a 10 kHz
// and a 50 Hz timer, and checks of what MAME's scheduler does with them:
// the slices each CPU is given (to the next timer, the quantum, the
// target moved back to a CPU that stopped early), a handler that writes a
// latch through synchronize (ending its slice; the other CPU caught up to
// it), the perfect quantum that write asks for (1 us slices for 250 us,
// until the timeslice after it ends), an IRQ line set with HOLD_LINE and
// let go at the acknowledge, a RESET line (the CPU's cycles eaten while
// held, then its reset), the epoch moving on, and a time the board keeps.
// Then 20 s, past the 9 s where a time left behind (a timer's start, a
// kept time) once ran off int64's end, with the checker watching for it.
//
//   cc -std=c11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-missing-field-initializers lib/sched/test.c -o schedtest && ./schedtest
#include <stdio.h>
#include <string.h>

#include "sched.h"

static int fails;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---- the toy CPUs: <cpu>_run, _abort, _done as sched.h asks ------------------------------
typedef struct {
	int icount, cycles_running, cycles_stolen;
	uint64_t total;                     // cycles since its reset
	int irq;                            // its IRQ line as set
	int resets;
} toy_t;
static toy_t toy[2];
static int req[2][1024], nreq[2];       // the cycles each run was given
enum { A, B };
enum { L_IRQ, L_RESET };                // B's lines
static void cpu_step(int d, uint64_t cycle);

static int toy_run(int d, int cycles) {
	toy_t *t = &toy[d];
	if (nreq[d] < 1024) req[d][nreq[d]++] = cycles;
	t->cycles_running = cycles;
	t->cycles_stolen = 0;
	t->icount = cycles;
	while (t->icount > 0) {
		cpu_step(d, t->total + (uint64_t)(t->cycles_running - t->icount));   // an instruction starts
		t->icount -= 1;
	}
	int ran = cycles - t->icount - t->cycles_stolen;
	t->total += (uint64_t)ran;
	return ran;
}
static void toy_abort(int d) {
	toy_t *t = &toy[d];
	if (t->icount > 0) {
		t->cycles_stolen += t->icount;
		t->cycles_running -= t->icount;
		t->icount = 0;
	}
}
static int toy_done(int d) { return toy[d].cycles_running - toy[d].icount; }
static void toy_reset(int d) { toy[d].total = 0; toy[d].irq = 0; toy[d].resets++; }

#define SCHED_CPUS 2
#define SCHED_RUN(d, n) toy_run(d, n)
#define SCHED_ABORT(d) toy_abort(d)
#define SCHED_DONE(d) toy_done(d)
#define SCHED_RESET(d) toy_reset(d)
#include "sched.c"

// ---- the board -----------------------------------------------------------------------------
static int t10k, t50;
static int latch = -1;
static sched_time_t latch_at;
static uint64_t latch_a, latch_b;       // the CPUs' totals as the latch is written
static int acked_vector = -1;
static uint64_t acked_at;
static uint64_t a_at[4], b_at[4];       // the totals at the first 50 Hz ticks
static int n50;
static sched_time_t vbl;                // kept: the last 50 Hz tick

static void set_irq_b(int state) { toy[B].irq = state; }
static int once_n;                      // the one-shots' firings, and the last one's time in us
static uint64_t once_us;
static void cb_once(int param) {
	(void)param;
	once_n++;
	once_us = sched_ticks(sched_now(), 1000000);
}
static void cb_latch(int param) {       // the latch's write, synchronized
	latch = param;
	latch_at = sched_now();
	latch_a = sched_total_cycles(A);
	latch_b = sched_total_cycles(B);
	sched_set_input(L_IRQ, SCHED_HOLD_LINE);
}
static void cb_10k(int param) { (void)param; }
static void cb_50(int param) {
	(void)param;
	vbl = sched_now();
	if (n50 < 4) {
		a_at[n50] = sched_total_cycles(A);
		b_at[n50] = sched_total_cycles(B);
	}
	n50++;
	if (n50 == 1) sched_set_input(L_RESET, SCHED_ASSERT_LINE);
	if (n50 == 2) sched_set_input(L_RESET, SCHED_CLEAR_LINE);
}
static void cpu_step(int d, uint64_t cycle) {
	if (d == A && cycle == 150) {       // A writes the latch: a synchronize, and the perfect quantum
		CHECK(sched_now() == SCHED_USEC(150), "A's time at its cycle 150: %lld", (long long)sched_now());
		sched_synchronize(cb_latch, 42);
		sched_perfect_quantum(SCHED_USEC(250));
	}
	if (d == B && toy[B].irq && acked_vector < 0) {     // B takes the interrupt
		acked_at = cycle;
		acked_vector = sched_irq_ack(L_IRQ);
	}
}

// ---- sched_ticks' arithmetic: the divide by 1e9 by a multiply ---------------------------
static uint64_t rng = 0x9e3779b97f4a7c15u;
static uint64_t rnd(void) {
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng;
}
static void ticks_test(void) {
	static const uint64_t edge[] = {0, 1, 999999999, 1000000000, 1000000001, 999999999999999999u, 1000000000000000000u,
					(1ull << 62) - 1, 1ull << 62, (1ull << 63) - 1, 511, 512, 1953125ull * 512 - 1, 1953125ull * 512};
	for (int i = 0; i < 2000000; i++) {
		uint64_t x = i < (int)(sizeof edge / sizeof edge[0]) ? edge[i] : rnd() >> (1 + rnd() % 40);
		x &= (1ull << 63) - 1;
		uint64_t r;
		const uint64_t q = s_div1e9(x, &r);
		if (q != x / 1000000000u || r != x % 1000000000u) {
			CHECK(0, "s_div1e9(%llu): %llu r %llu", (unsigned long long)x, (unsigned long long)q, (unsigned long long)r);
			break;
		}
	}
#ifdef __SIZEOF_INT128__
	for (int i = 0; i < 2000000; i++) {
		const int64_t a = (int64_t)(rnd() % (uint64_t)SCHED_SEC);
		const uint32_t f = i & 1 ? (uint32_t)rnd() : (uint32_t)(rnd() % 100000000u);
		const uint64_t want = (uint64_t)((unsigned __int128)a * f / (unsigned __int128)SCHED_SEC);
		if (s_mul_frac(a, f) != want) {
			CHECK(0, "s_mul_frac(%lld, %u): %llu, want %llu", (long long)a, f, (unsigned long long)s_mul_frac(a, f),
			      (unsigned long long)want);
			break;
		}
	}
#endif
}

// ---- a screen: Galaga's set_raw(6.144 MHz, 384, 0, 288, 264, 0, 224) ----------------------
static sched_screen_t scr;
static int frames_drawn, vbl_on, vbl_off, order_bad;
static sched_time_t first_begin, first_end;
static int begin_vpos = -1, end_vpos = -1;
static void scr_frame(void) {
	frames_drawn++;
	if (vbl_on != vbl_off) order_bad++;          // drawn before vblank(1)
}
static void scr_vblank(int state) {
	if (state) {
		if (++vbl_on == 1) first_begin = sched_now(), begin_vpos = sched_screen_vpos(&scr);
		if (!sched_screen_vblank(&scr) || vbl_on != frames_drawn) order_bad++;
	} else {
		if (++vbl_off == 1) first_end = sched_now(), end_vpos = sched_screen_vpos(&scr);
		if (sched_screen_vblank(&scr)) order_bad++;
	}
}
static void screen_test(void) {
	memset(toy, 0, sizeof toy);
	nreq[A] = nreq[B] = 0;
	sched_init();
	sched_cpu(A, 1000000, 1, 1);
	sched_cpu(B, 2000000, 1, 1);
	sched_screen_raw(&scr, 6144000, 384, 0, 288, 264, 0, 224);
	const sched_time_t pix = SCHED_SEC / 6144000, frame = pix * 384 * 264, scan = frame / 264;
	CHECK(scr.frame == frame && scr.scan == scan && scr.pixel == pix && scr.vblank_period == scan * 40,
	      "the screen's timing: %lld %lld %lld %lld", (long long)scr.frame, (long long)scr.scan, (long long)scr.pixel,
	      (long long)scr.vblank_period);
	sched_screen_start(&scr, scr_frame, scr_vblank);
	for (int d = 0; d < 2; d++) sched_reset_cpu(d);
	// at power on the beam is at line 224 (the VBLANK's start), and the
	// first VBLANK starts a frame later
	CHECK(sched_screen_vpos(&scr) == 224 && sched_screen_hpos(&scr) == 0, "the beam at power on: %d, %d",
	      sched_screen_vpos(&scr), sched_screen_hpos(&scr));
	CHECK(sched_screen_until(&scr, 64, 0) == scan * (40 + 64), "to line 64: %lld", (long long)sched_screen_until(&scr, 64, 0));
	CHECK(sched_screen_until(&scr, 224, 0) == frame, "to line 224: %lld", (long long)sched_screen_until(&scr, 224, 0));
	CHECK(sched_screen_vblank(&scr), "in the VBLANK at power on");
	sched_run_to(20000, 1000000);       // 20 ms
	CHECK(first_begin == frame && begin_vpos == 224, "the first VBLANK: at %lld, line %d", (long long)first_begin, begin_vpos);
	CHECK(first_end == frame + scan * 40 && end_vpos == 0, "its end: at %lld, line %d", (long long)first_end, end_vpos);
	sched_run_to(2500000, 1000000);     // 2.5 s, over the epoch twice
	// (the last slice runs on to its timer, past 2.5 s: every VBLANK up to the base)
	const long long want = ((long long)sched_epoch() * SCHED_SEC + sched_base()) / frame;
	CHECK(vbl_on == want && frames_drawn == want && order_bad == 0, "VBLANKs in 2.5 s: %d (drawn %d, %d out of order), want %lld",
	      vbl_on, frames_drawn, order_bad, want);
	CHECK(scr.frame_number == (uint32_t)vbl_off, "frame_number %u, ends %d", (unsigned)scr.frame_number, vbl_off);
	// the beam now: from the kept VBLANK start
	const sched_time_t since = sched_now() - scr.vblank_start + pix / 2;
	CHECK(sched_screen_vpos(&scr) == (int)((224 + since / scan) % 264), "the beam's line at 2.5 s: %d", sched_screen_vpos(&scr));
}

int main(void) {
	ticks_test();
	sched_init();
	sched_cpu(A, 1000000, 1, 1);
	sched_cpu(B, 2000000, 1, 1);
	sched_line(L_IRQ, B, SCHED_LINE_NORMAL, 0xff, set_irq_b);
	sched_line(L_RESET, B, SCHED_LINE_RESET, 0, NULL);
	t10k = sched_timer_alloc(cb_10k);
	t50 = sched_timer_alloc(cb_50);
	sched_timer_adjust(t10k, SCHED_HZ(10000), 0, SCHED_HZ(10000));
	sched_timer_adjust(t50, SCHED_HZ(50), 0, SCHED_HZ(50));
	sched_keep(&vbl);
	for (int d = 0; d < 2; d++) {       // the machine's reset
		sched_reset_cpu(d);
		toy_reset(d);
	}
	toy[A].resets = toy[B].resets = 0;

	sched_run_to(500, 1000000);         // to 500 us
	// slice 1 to the 10 kHz timer; slice 2 to 200 us, A stopped after its
	// cycle 150 (151 run), B to there; then 1 us slices to 400 us (the
	// quantum's 250 us from 150, kept to the timeslice that starts at 400)
	CHECK(latch == 42 && latch_at == SCHED_USEC(150), "the latch: %d at %lld", latch, (long long)latch_at);
	CHECK(latch_a == 151 && latch_b == 302, "at the latch: A %llu, B %llu cycles; want 151, 302", (unsigned long long)latch_a,
	      (unsigned long long)latch_b);
	CHECK(nreq[A] >= 252 && req[A][0] == 100 && req[A][1] == 100, "A's first slices: %d, %d", req[A][0], req[A][1]);
	CHECK(req[B][0] == 200 && req[B][1] == 102, "B's first slices: %d, %d; want 200, 102", req[B][0], req[B][1]);
	int perfect = 0;
	while (2 + perfect < nreq[B] && req[B][2 + perfect] == 2) perfect++;
	CHECK(perfect == 249, "B's 1 us slices: %d, want 249", perfect);
	CHECK(2 + perfect < nreq[B] && req[B][2 + perfect] == 200, "B's slice after the perfect quantum: %d, want 200",
	      req[B][2 + perfect]);
	CHECK(acked_vector == 0xff && acked_at == 302 && toy[B].irq == 0 && sched_input_state(L_IRQ) == SCHED_CLEAR_LINE,
	      "the IRQ: vector %02x at B's cycle %llu, line %d", acked_vector, (unsigned long long)acked_at, toy[B].irq);

	sched_run_to(60000, 1000000);       // to 60 ms
	CHECK(n50 == 3, "50 Hz ticks: %d", n50);
	CHECK(a_at[0] == 20000 && b_at[0] == 40000, "at 20 ms: A %llu, B %llu", (unsigned long long)a_at[0],
	      (unsigned long long)b_at[0]);
	CHECK(b_at[1] == 80000, "at 40 ms, B's total with the cycles eaten in reset: %llu, want 80000", (unsigned long long)b_at[1]);
	CHECK(toy[B].resets == 1 && b_at[2] == 40000 && a_at[2] == 60000, "B's reset at 40 ms: %d resets, B %llu at 60 ms",
	      toy[B].resets, (unsigned long long)b_at[2]);

	sched_run_to(2500000, 1000000);     // to 2.5 s, over the epoch twice
	CHECK(sched_epoch() == 2, "the epoch: %u", (unsigned)sched_epoch());
	CHECK(sched_total_cycles(A) == 2500000, "A at 2.5 s: %llu", (unsigned long long)sched_total_cycles(A));
	CHECK(sched_total_cycles(B) == 4920000, "B at 2.5 s: %llu", (unsigned long long)sched_total_cycles(B));
	CHECK(sched_ticks(sched_now(), 1000) == 2500, "now: %llu ms", (unsigned long long)sched_ticks(sched_now(), 1000));
	CHECK(sched_ticks(vbl, 50) == 125 && n50 == 125, "the kept time: tick %llu of 50 Hz (%d ticks)",
	      (unsigned long long)sched_ticks(vbl, 50), n50);

	// On to 20 s with times left behind for good: a timer never set, a
	// one-shot that fired at 3 s, one turned off at 3.5 s while due at 4 s,
	// and a kept time last set at 2.5 s. Each stops at SCHED_LONG_AGO, 8 s
	// before the epoch, instead of running off int64's end at about 9 s
	// (UBSan stops the test there if it does).
	static sched_time_t kept_old;
	kept_old = sched_now();
	sched_keep(&kept_old);
	const int t_idle = sched_timer_alloc(cb_once);
	const int t_once = sched_timer_alloc(cb_once);
	const int t_off = sched_timer_alloc(cb_once);
	sched_timer_adjust(t_once, SCHED_MSEC(500), 1, SCHED_NEVER);
	sched_timer_adjust(t_off, SCHED_MSEC(1500), 2, SCHED_NEVER);
	sched_run_to(3500000, 1000000);
	CHECK(once_n == 1 && once_us == 3000000, "the one-shot: %d at %llu us", once_n, (unsigned long long)once_us);
	sched_timer_enable(t_off, false);
	sched_run_to(20000000, 1000000);
	CHECK(sched_ticks(sched_base(), 1000000) == 20000000, "the base at 20 s: %llu us",
	      (unsigned long long)sched_ticks(sched_base(), 1000000));
	CHECK(sched_total_cycles(A) == 20000000, "A at 20 s: %llu", (unsigned long long)sched_total_cycles(A));
	CHECK(sched_total_cycles(B) == 39920000, "B at 20 s: %llu", (unsigned long long)sched_total_cycles(B));
	CHECK(n50 == 1000 && sched_ticks(vbl, 50) == 1000, "the 50 Hz timer at 20 s: %d ticks, the kept time tick %llu", n50,
	      (unsigned long long)sched_ticks(vbl, 50));
	CHECK(once_n == 1, "the one-shot turned off fired: %d", once_n);
	CHECK(kept_old == SCHED_LONG_AGO, "a kept time left alone: %lld", (long long)kept_old);
	CHECK(sched_timer_elapsed(t_idle) >= 8 * SCHED_SEC && sched_timer_elapsed(t_once) >= 8 * SCHED_SEC,
	      "elapsed, left alone: %lld, %lld", (long long)sched_timer_elapsed(t_idle), (long long)sched_timer_elapsed(t_once));
	sched_timer_adjust(t_once, SCHED_MSEC(1), 3, SCHED_NEVER);
	sched_run_to(20002000, 1000000);
	CHECK(once_n == 2 && once_us == 20001000, "the one-shot set again at 20 s: %d at %llu us", once_n,
	      (unsigned long long)once_us);
	sched_timer_enable(t_off, true);     // long overdue: it fires at once
	sched_run_to(20003000, 1000000);
	CHECK(once_n == 3, "the one turned off, back on: %d", once_n);

	screen_test();

	if (fails) {
		printf("lib/sched: %d failed\n", fails);
		return 1;
	}
	printf("lib/sched: ok\n");
	return 0;
}
