// lib/mb88/test.c -- a smoke test of the MB88xx core: small hand-made
// programs (no ROM bytes from anywhere), their ports, interrupts, timer and
// serial port, run in one slice and in slices of every size up to 40, which
// must give the same log, registers and cycle counts. Exits 1 on a failure.
// Build and run (README.md):
//   cc -std=c11 -O1 -Wall -Wextra -Ilib lib/mb88/test.c -o /tmp/mb88test && /tmp/mb88test
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "mb88/mb88.h"

static uint8_t rom[0x800];
static char evlog[8192];
static size_t evlen;
static int fails;
static uint8_t k_port = 0x5, r_pins[4] = {0x1, 0x2, 0x4, 0x8};
static int abort_on_o, serial_state = -1, rearms;

static void ev(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(evlog + evlen, sizeof evlog - evlen, fmt, ap);
    va_end(ap);
    if (n > 0 && evlen + (size_t)n < sizeof evlog) evlen += (size_t)n;
}

static void o_w(mb88_t *m, unsigned d, unsigned mask) {
    ev("O=%02X/%02X@%" PRIu64 " ", d, mask, mb88_total(m));
    if (abort_on_o) mb88_abort(m);
}
static void r_w(mb88_t *m, unsigned p, unsigned d) {
    ev("R%u=%X@%" PRIu64 " ", p, d, mb88_total(m));
    r_pins[p & 3] = (uint8_t)(d & 0x0f);
}

// the default copy: mb88_run (an MB8843: 1K, 64 nibbles, the 8-bit PLA)
#define MB88_ROM            rom
#define MB88_K_R()          k_port
#define MB88_R_R(p)         r_pins[(p) & 3]
#define MB88_R_W(p, d)      r_w(m, (p), (d))
#define MB88_O_W(d, mask)   o_w(m, (d), (mask))
#define MB88_P_W(d)         ev("P=%X@%" PRIu64 " ", (unsigned)(d), mb88_total(m))
#define MB88_SERIAL(m, p)   (ev("SER%02X ", (unsigned)(p)), serial_state = ((p) & 0x30) == 0x20)
#define MB88_SERIAL_REARM(m) (ev("REARM "), rearms++, serial_state = 1)
#include "mb88/mb88.c"

// a second copy, private: an MB8841's 2K and 128 nibbles, a 4-bit PLA
static const uint8_t pla4[32] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa,
                                 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x0f, 0x1e, 0x2d, 0x3c, 0x4b, 0x5a,
                                 0x69, 0x78, 0x87, 0x96, 0xa5, 0xb4, 0xc3, 0xd2, 0xe1, 0xf0};
#define MB88_NAME(x)        big_##x
#define MB88_API            static
#define MB88_ROM            rom
#define MB88_ROM_MASK       0x7ff
#define MB88_RAM_MASK       0x7f
#define MB88_PLA(i)         pla4[(i) & 0x1f]
#define MB88_O_W(d, mask)   o_w(m, (d), (mask))
#define MB88_P_W(d)         ev("P=%X@%" PRIu64 " ", (unsigned)(d), mb88_total(m))
#include "mb88/mb88.c"

static void check(int ok, const char *what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        fails++;
    }
}

static void load(unsigned at, const uint8_t *code, size_t n) { memcpy(rom + at, code, n); }

// the state a run leaves, for comparing runs
static void state(const mb88_t *m, char *out, size_t n) {
    snprintf(out, n, "PC=%03X A=%X X=%X Y=%X SI=%u fl=%02X pio=%02X TH=%X TL=%X TP=%u SB=%X total=%" PRIu64,
             mb88_pc(m), m->A, m->X, m->Y, m->SI, mb88_flags(m), m->pio, m->TH, m->TL, m->TP, m->SB, m->total);
}

// What a program's run does to the pins between slices: at cycle `at`,
// call `fn`. The runs below stop a slice at each event's cycle, so the
// events land between the same instructions however the slices fall.
typedef struct {
    uint64_t at;
    void (*fn)(mb88_t *m);
} event_t;

static void irq_on(mb88_t *m) { mb88_set_irq(m, 1); }
static void irq_off(mb88_t *m) { mb88_set_irq(m, 0); }
static void tc_hi(mb88_t *m) { mb88_set_tc(m, 1); }
static void tc_lo(mb88_t *m) { mb88_set_tc(m, 0); }
static void ser_tick(mb88_t *m) {
    if (serial_state == 1 && !mb88_serial_tick(m, 1)) serial_state = 0;
}

// run `cycles` in slices of `slice` (0: one slice), the events between
static void run(mb88_t *m, int (*runner)(mb88_t *, int), uint64_t cycles, int slice, const event_t *evs, int nev) {
    int e = 0;
    while (m->total < cycles) {
        while (e < nev && evs[e].at <= m->total) evs[e++].fn(m);
        uint64_t to = cycles;
        if (e < nev && evs[e].at < to) to = evs[e].at;
        int n = (int)(to - m->total);
        if (slice && n > slice) n = slice;
        runner(m, n);
    }
}

typedef struct {
    const char *name;
    int big;                            // the second copy
    uint64_t cycles;
    const event_t *evs;
    int nev;
    const char *want_log, *want_state;  // NULL: print it
} prog_t;

static void setup_alu(void) {
    // li 3, ai 5, ai 10 (carry), lxi 2, lyi 4, st, li 15, adc, daa, sbc,
    // outP, setc, outO (high half), rstc, li 7, outO (low half), inK, outP,
    // lyi 2, inR, outP, setR (Y 2: R0 bit 2), rstD 0, tstD 1, jmp to the end
    static const uint8_t p[] = {0x93, 0x75, 0x7a, 0x5a, 0x84, 0x1d, 0x9f, 0x0e, 0x10, 0x1e, 0x02, 0x21, 0x01,
                                0x23, 0x97, 0x01, 0x12, 0x02, 0x82, 0x13, 0x02, 0x20, 0x44, 0x49, 0x00, 0xd8};
    load(0, p, sizeof p);
}
static void setup_calls(void) {
    // page 0: call 085 (page 2, 05), outP, jpl 0c3 (page 3, 03); page 2 at 05:
    // li 9, rts; page 3 at 03: li 2, jpa 01 (page 1, PC A * 4 = 08); page 1
    // at 08: outP, then jmp 08 (a 1-instruction loop)
    static const uint8_t p0[] = {0x60, 0x85, 0x02, 0x68, 0xc3};
    static const uint8_t p2[] = {0x99, 0x2c};
    static const uint8_t p3[] = {0x92, 0x3d, 0x01};
    static const uint8_t p1[] = {0x02, 0xc8};
    load(0x000, p0, sizeof p0);
    load(0x085, p2, sizeof p2);
    load(0x0c3, p3, sizeof p3);
    load(0x048, p1, sizeof p1);
}
static void setup_timer(void) {
    // 00: jmp 08 (02-07 are the vectors); 04 (the timer): li 1, outP, rti;
    // 08: li 15, tath, li 14, tatl, en 82 (internal clock, timer
    // interrupt), then 0d: ttla, outP, jmp 0d
    static const uint8_t p[] = {0xc8, 0x00, 0x00, 0x00, 0x91, 0x02, 0x3c, 0x00, 0x9f, 0x05, 0x9e,
                                0x06, 0x3e, 0x82, 0x16, 0x02, 0xce};
    load(0, p, sizeof p);
}
static void setup_irq(void) {
    // 00: jmp 08; 02 (IRQ): li 3, outP, rti; 08: en 04 (the IRQ pin's
    // interrupt), setc, then 0b: tstc, li 0, outP, jmp 0b
    static const uint8_t p[] = {0xc8, 0x00, 0x93, 0x02, 0x3c, 0x00, 0x00, 0x00,
                                0x3e, 0x04, 0x21, 0x28, 0x90, 0x02, 0xcb};
    load(0, p, sizeof p);
}
static void setup_tc(void) {
    // en 40 (the TC pin counts), then 02: ttla, outP, jmp 02
    static const uint8_t p[] = {0x3e, 0x40, 0x16, 0x02, 0xc2};
    load(0, p, sizeof p);
}
static void setup_serial(void) {
    // 00: jmp 0c; 06 (serial): tsa, outP, tsts, rti; 0c: en 21 (the serial
    // clock and its interrupt), then 0e: jmp 0e
    static const uint8_t p[] = {0xcc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x02,
                                0x27, 0x3c, 0x00, 0x00, 0x3e, 0x21, 0xce};
    load(0, p, sizeof p);
}
static void setup_big(void) {
    // the second copy: lxi 7, lyi 15, li 9, st (RAM 7F), li 6, setc, outO
    // (index 16), call 4c0 (page 19: beyond 1K), outP, jmp 09 there and back
    static const uint8_t p[] = {0x5f, 0x8f, 0x99, 0x1d, 0x96, 0x21, 0x01, 0x64, 0xc0, 0x02, 0xc9};
    static const uint8_t far[] = {0x9c, 0x2c};       // li 12, rts
    load(0, p, sizeof p);
    load(0x4c0, far, sizeof far);
}

static const event_t irq_evs[] = {{9, irq_on}, {12, irq_off}, {30, irq_on}, {40, irq_off}};
static const event_t tc_evs[] = {{5, tc_hi}, {8, tc_lo}, {11, tc_hi}, {20, tc_lo}, {21, tc_hi}, {29, tc_lo}};
static event_t ser_evs[24];

static int fixed_run(mb88_t *m, int n) { return mb88_run(m, n); }
static int big_run_(mb88_t *m, int n) { return big_run(m, n); }

static void one(const prog_t *p, void (*setup)(void)) {
    char first_log[sizeof evlog], first_state[256];
    for (int slice = 0; slice <= 40; slice++) {
        memset(rom, 0, sizeof rom);
        setup();
        mb88_t m = {0};
        mb88_init(&m);
        mb88_reset(&m);
        k_port = 0x5;
        r_pins[0] = 0x1, r_pins[1] = 0x2, r_pins[2] = 0x4, r_pins[3] = 0x8;
        serial_state = -1;
        rearms = 0;
        evlen = 0;
        evlog[0] = 0;
        run(&m, p->big ? big_run_ : fixed_run, p->cycles, slice, p->evs, p->nev);
        char st[256];
        state(&m, st, sizeof st);
        if (p->big) {
            char ram[32];
            snprintf(ram, sizeof ram, " ram7F=%X ram3F=%X", m.ram[0x7f], m.ram[0x3f]);
            strncat(st, ram, sizeof st - strlen(st) - 1);
        }
        if (slice == 0) {
            strcpy(first_log, evlog);
            strcpy(first_state, st);
            if (!p->want_log) printf("%s log:   %s\n%s state: %s\n", p->name, evlog, p->name, st);
            else {
                check(!strcmp(evlog, p->want_log), p->name);
                check(!strcmp(st, p->want_state), p->name);
                if (strcmp(evlog, p->want_log) || strcmp(st, p->want_state))
                    printf("  got  %s\n       %s\n  want %s\n       %s\n", evlog, st, p->want_log, p->want_state);
            }
        } else if (strcmp(evlog, first_log) || strcmp(st, first_state)) {
            printf("FAIL: %s in slices of %d\n  %s\n  %s\n", p->name, slice, evlog, st);
            fails++;
            break;
        }
    }
}

int main(void) {
    for (int i = 0; i < 24; i++) ser_evs[i] = (event_t){(uint64_t)(10 + 6 * i), ser_tick};

    const prog_t alu = {"alu", 0, 30, NULL, 0,
                        "P=A@10 O=A0/F0@12 O=A7/0F@15 P=5@17 P=4@20 R0=5@21 R0=4@22 ",
                        "PC=018 A=4 X=2 Y=2 SI=0 fl=01 pio=00 TH=0 TL=0 TP=0 SB=0 total=30"};
    one(&alu, setup_alu);

    const prog_t calls = {"calls", 0, 20, NULL, 0,
                          "P=9@4 P=2@10 P=2@12 P=2@14 P=2@16 P=2@18 ",
                          "PC=048 A=2 X=0 Y=0 SI=0 fl=01 pio=00 TH=0 TL=0 TP=0 SB=0 total=20"};
    one(&calls, setup_calls);

    // the en's 2 cycles count (it ends at 7), so the prescaler reaches 32 at
    // 37 (TL 14 -> 15) and 69 (TL and TH to 0: VF, and the interrupt to 04
    // after 3 cycles, at 72)
    const prog_t timer = {"timer", 0, 90, NULL, 0,
                          "P=E@8 P=E@11 P=E@14 P=E@17 P=E@20 P=E@23 P=E@26 P=E@29 P=E@32 P=E@35 P=F@38 P=F@41 "
                          "P=F@44 P=F@47 P=F@50 P=F@53 P=F@56 P=F@59 P=F@62 P=F@65 P=F@68 P=1@73 P=0@77 P=0@80 "
                          "P=0@83 P=0@86 P=0@89 ",
                          "PC=010 A=0 X=0 Y=0 SI=0 fl=0B pio=82 TH=0 TL=0 TP=21 SB=0 total=90"};
    one(&timer, setup_timer);

    // a rising edge at 9 and at 30; the interrupt comes after the
    // instruction under way, and RTI gives back CF (1) but not A
    const prog_t irq = {"irq", 0, 50, irq_evs, 4,
                        "P=0@6 P=3@14 P=3@16 P=0@20 P=0@24 P=0@28 P=3@35 P=0@38 P=0@42 P=0@46 ",
                        "PC=00D A=0 X=0 Y=0 SI=0 fl=07 pio=04 TH=0 TL=0 TP=0 SB=0 total=50"};
    one(&irq, setup_irq);

    // each falling edge of TC counts TL
    const prog_t tc = {"tc", 0, 32, tc_evs, 6, "P=0@3 P=0@6 P=1@9 P=1@12 P=1@15 P=1@18 P=2@21 P=2@24 P=2@27 P=3@30 ",
                       "PC=002 A=3 X=0 Y=0 SI=0 fl=01 pio=40 TH=0 TL=3 TP=0 SB=0 total=32"};
    one(&tc, setup_tc);

    // the 4th tick fills the register (SI 1: F) and interrupts; TSTS
    // empties it, and 4 ticks more fill it again
    const prog_t ser = {"serial", 0, 160, ser_evs, 24, "SER21 P=F@33 P=F@63 P=F@93 P=F@123 P=F@153 ",
                        "PC=00E A=F X=0 Y=0 SI=0 fl=01 pio=21 TH=0 TL=0 TP=0 SB=F total=160"};
    one(&ser, setup_serial);

    // RAM 7F (not 3F), the PLA's byte for index 16, a call to page 19
    const prog_t big = {"big", 1, 20, NULL, 0, "O=69/FF@6 P=C@11 P=C@13 P=C@15 P=C@17 P=C@19 ",
                        "PC=00A A=C X=7 Y=F SI=0 fl=05 pio=00 TH=0 TL=0 TP=0 SB=0 total=20 ram7F=9 ram3F=0"};
    one(&big, setup_big);

    // the serial clock gives up after 1000 ticks with nobody at the register
    {
        mb88_t m = {0};
        mb88_init(&m);
        mb88_reset(&m);
        m.sf = 1;
        int ticks = 0;
        while (mb88_serial_tick(&m, 0)) ticks++;
        check(ticks == MB88_SERIAL_GIVE_UP - 1 && m.SBcount == MB88_SERIAL_GIVE_UP, "serial give-up");
    }
    // TSTS after the clock gave up starts it again
    {
        memset(rom, 0, sizeof rom);
        rom[0] = 0x27;                  // tsts
        mb88_t m = {0};
        mb88_init(&m);
        mb88_reset(&m);
        m.sf = 1;
        m.SBcount = MB88_SERIAL_GIVE_UP;
        evlen = 0;
        evlog[0] = 0;
        rearms = 0;
        mb88_run(&m, 1);
        check(rearms == 1 && m.SBcount == 0 && m.sf == 0 && m.st == 0 && !strcmp(evlog, "REARM "), "rearm");
    }
    // an abort from a connection ends the slice there
    {
        memset(rom, 0, sizeof rom);
        setup_alu();
        mb88_t m = {0};
        mb88_init(&m);
        mb88_reset(&m);
        evlen = 0;
        abort_on_o = 1;
        const int ran = mb88_run(&m, 30);
        abort_on_o = 0;
        check(ran == 13 && m.total == 13 && mb88_pc(&m) == 0x00d, "abort");
    }

    if (fails) {
        printf("mb88: %d failed\n", fails);
        return 1;
    }
    printf("mb88: all passed\n");
    return 0;
}
