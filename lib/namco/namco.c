// license:BSD-3-Clause
// copyright-holders:Mike Harris, Aaron Giles
//
// namco.c -- Namco's 06XX, 51XX, 53XX and 54XX (namco.h), from MAME 0.288's
// src/mame/namco/namco06.cpp, namco51.cpp (Mike Harris, Aaron Giles),
// namco53.cpp and namco54.cpp (Aaron Giles), and the Galaga plugin's
// board, which matched MAME frame by frame with them. Each MCU is a copy of
// lib/mb88's template with the chip's wiring.
//
// Ported by the Parrot Cart contributors. MAME's license is BSD-3-Clause
// (LICENSE).
#include "namco/namco.h"

#include <string.h>

#include "sched/sched.h"

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define NAMCO_HOT __attribute__((section(".time_critical.namco")))
#else
#define NAMCO_HOT
#endif

void (*namco_trace)(int d, const mb88_t *m);
uint32_t namco_idle_turns;

// ---- the chips' state ----------------------------------------------------------------------
typedef struct {
    mb88_t m;
    bool on;
    namco_cfg_t c;
    int tm_ser;                         // the MB88's serial timer
    uint8_t rom[0x400];                 // the program (a copy, for the fetches' sake)
    uint8_t port_o, rw, cmd;            // the device's own: 51XX m_portO and m_rw,
                                        // 53XX m_portO, 54XX m_latched_cmd
} chip_t;

static chip_t s51, s53, s54;

static inline uint8_t chip_in(const chip_t *c, int n) { return c->c.in ? (uint8_t)(c->c.in(n) & 0x0f) : 0; }

// the serial clock (mb88xx.cpp's pio_enable and serial_timer; lib/mb88's README)
static void serial(chip_t *c, uint8_t newpio) {
    if ((newpio & 0x30) == 0x20)
        sched_timer_adjust(c->tm_ser, SCHED_HZ(c->c.clock / MB88_SERIAL_DIVIDER), c->c.cpu, SCHED_HZ(c->c.clock / MB88_SERIAL_DIVIDER));
    else
        sched_timer_adjust(c->tm_ser, SCHED_NEVER, c->c.cpu, SCHED_NEVER);   // 0 (anything else: a fatal error in MAME)
}

#ifdef NAMCO_TRACE
#define NAMCO_TRACE_(ch) do { if (namco_trace) namco_trace((ch)->c.cpu, &(ch)->m); } while (0)
#endif

// ---- the 51XX: K is the R/W line and the O port's low bits, R0-R3 the
// inputs; O goes to the 06XX through synchronize
static void cb_51_o(int param) { s51.port_o = (uint8_t)param; }   // O_w_sync and write_sync
static void cb_51_rw(int param) { s51.rw = (uint8_t)param; }      // rw_sync

// Its wait for the timer at 0182 (page 6, 02): TTLA / C / JPL 097 / JMP 02,
// 5 cycles a turn, going round while the timer's low nibble is the nibble
// at X:Y. Inside a slice nothing but the internal clock changes the timer,
// so the turns before its next count are taken at once. Each turn leaves A
// = TL, CF 0, ZF 1 and ST 1.
#ifndef NAMCO_NO_IDLE
static bool n51_idle_ok;
static inline void n51_idle(mb88_t *m) {
    if (!m->in_irq && (m->pending_irq & m->pio)) return;   // an interrupt comes first
    if ((m->ram[((m->X << 4) + m->Y) & 0x3f] & 0x0f) != m->TL) return;   // this turn leaves
    int k = (m->icount - 1) / 5;
    if (m->pio & 0x80) {
        const int room = (31 - m->TP) / 5;                // turns before the prescaler counts the timer
        if (room < k) k = room;
    }
    if (k <= 0) return;
    m->icount -= 5 * k;
    if (m->pio & 0x80) m->TP = (uint8_t)(m->TP + 5 * k);
    m->A = m->TL;
    m->cf = 0;
    m->zf = 1;
    m->st = 1;
    namco_idle_turns += (uint32_t)k;
}
#define MB88_IDLE_IF(pc) ((pc) == (0x06 << 6 | 0x02) && n51_idle_ok)
#define MB88_IDLE(m) n51_idle(m)
#endif
#ifdef NAMCO_TRACE
#define MB88_TRACE(m) NAMCO_TRACE_(&s51)
#endif
#define MB88_NAME(x) n51_##x
#define MB88_API static __attribute__((noinline))
#define MB88_ROM s51.rom
#define MB88_K_R() ((uint8_t)((s51.rw << 3) | (s51.port_o & 7)))
#define MB88_R_R(p) chip_in(&s51, (p))
#define MB88_O_W(d, mask) sched_synchronize(cb_51_o, (d))
#define MB88_P_W(d) do { if (s51.c.out) s51.c.out((uint8_t)(d)); } while (0)
#define MB88_SERIAL(m, p) serial(&s51, (p))
#define MB88_SERIAL_REARM(m) serial(&s51, 0x20)
#include "mb88/mb88.c"

// ---- the 53XX: K from the board, R0-R3 the DIP switches; O is latched
// for the 06XX's read as it's written
#ifdef NAMCO_TRACE
#define MB88_TRACE(m) NAMCO_TRACE_(&s53)
#endif
#define MB88_NAME(x) n53_##x
#define MB88_API static __attribute__((noinline))
#define MB88_ROM s53.rom
#define MB88_K_R() (s53.c.k ? (uint8_t)(s53.c.k() & 0x0f) : 0)
#define MB88_R_R(p) chip_in(&s53, (p))
#define MB88_O_W(d, mask) (s53.port_o = (uint8_t)(d))
#define MB88_P_W(d) do { if (s53.c.out) s53.c.out((uint8_t)(d)); } while (0)
#define MB88_SERIAL(m, p) serial(&s53, (p))
#define MB88_SERIAL_REARM(m) serial(&s53, 0x20)
#include "mb88/mb88.c"

// ---- the 54XX: K is the command's high nibble, R0 its low one; the O
// port's halves and R1 are the three sound outputs
static inline void n54_sound(int ch, uint8_t v) {
    if (s54.c.sound) s54.c.sound(ch, v);
}
static void cb_54_cmd(int param) { s54.cmd = (uint8_t)param; }    // write_sync
#ifdef NAMCO_TRACE
#define MB88_TRACE(m) NAMCO_TRACE_(&s54)
#endif
#define MB88_NAME(x) n54_##x
#define MB88_API static __attribute__((noinline))
#define MB88_ROM s54.rom
#define MB88_K_R() ((uint8_t)(s54.cmd >> 4))
#define MB88_R_R(p) ((p) == 0 ? (uint8_t)(s54.cmd & 0x0f) : 0)
#define MB88_R_W(p, d) do { if ((p) == 1) n54_sound(2, (uint8_t)((d) & 0x0f)); } while (0)
#define MB88_O_W(d, mask) n54_sound((mask) == 0x0f ? 0 : 1, (uint8_t)((mask) == 0x0f ? ((d) & 0x0f) : ((d) >> 4)))
#define MB88_SERIAL(m, p) serial(&s54, (p))
#define MB88_SERIAL_REARM(m) serial(&s54, 0x20)
#include "mb88/mb88.c"

// ---- the chips' pins -------------------------------------------------------------------------
static chip_t *chip_of(int d) {
    if (s51.on && s51.c.cpu == d) return &s51;
    if (s53.on && s53.c.cpu == d) return &s53;
    if (s54.on && s54.c.cpu == d) return &s54;
    return NULL;
}

static void tm_ser_cb(int d) {
    chip_t *c = chip_of(d);
    if (c && !mb88_serial_tick(&c->m, 0))     // SI: not wired on these chips (0)
        sched_timer_adjust(c->tm_ser, SCHED_NEVER, d, SCHED_NEVER);
}

static void set_51_irq(int s) { mb88_set_irq(&s51.m, s); }
static void set_51_tc(int s) { mb88_set_tc(&s51.m, s); }
static void set_53_irq(int s) { mb88_set_irq(&s53.m, s); }
static void set_54_irq(int s) { mb88_set_irq(&s54.m, s); }

static void chip_init(chip_t *c, const namco_cfg_t *cfg, void (*irq)(int), void (*tc)(int)) {
    memset(c, 0, sizeof *c);
    c->c = *cfg;
    c->on = true;
    if (cfg->rom) memcpy(c->rom, cfg->rom, sizeof c->rom);
    c->m.user = c;
    mb88_init(&c->m);                   // device_start; the machine's reset resets it
    sched_cpu(cfg->cpu, cfg->clock, 6, 1);
    sched_line(cfg->line, cfg->cpu, SCHED_LINE_RESET, 0, NULL);
    sched_line(cfg->line + 1, cfg->cpu, SCHED_LINE_NORMAL, 0, irq);
    if (tc) sched_line(cfg->line + 2, cfg->cpu, SCHED_LINE_NORMAL, 0, tc);
    c->tm_ser = sched_timer_alloc(tm_ser_cb);
}

void namco51_init(const namco_cfg_t *c) {
    chip_init(&s51, c, set_51_irq, set_51_tc);
#ifndef NAMCO_NO_IDLE
    static const uint8_t loop[] = {0x16, 0x2e, 0x68, 0x97, 0xc2};
    n51_idle_ok = !memcmp(s51.rom + 0x182, loop, sizeof loop);
#endif
}
void namco53_init(const namco_cfg_t *c) { chip_init(&s53, c, set_53_irq, NULL); }
void namco54_init(const namco_cfg_t *c) { chip_init(&s54, c, set_54_irq, NULL); }

// reset(state): the incoming signal is active low
void namco51_reset_w(int state) { sched_set_input(s51.c.line, state ? SCHED_CLEAR_LINE : SCHED_ASSERT_LINE); }
void namco53_reset_w(int state) { sched_set_input(s53.c.line, state ? SCHED_CLEAR_LINE : SCHED_ASSERT_LINE); }
void namco54_reset_w(int state) { sched_set_input(s54.c.line, state ? SCHED_CLEAR_LINE : SCHED_ASSERT_LINE); }
void namco51_vblank(int state) { sched_set_input(s51.c.line + 2, state ? SCHED_CLEAR_LINE : SCHED_ASSERT_LINE); }

void namco51_chip_select(int state) { sched_set_input(s51.c.line + 1, state ? SCHED_ASSERT_LINE : SCHED_CLEAR_LINE); }
void namco51_rw(int state) { sched_synchronize(cb_51_rw, state); }
uint8_t namco51_read(void) { return s51.port_o; }
void namco51_write(uint8_t d) { sched_synchronize(cb_51_o, d); }
void namco53_chip_select(int state) { sched_set_input(s53.c.line + 1, state ? SCHED_ASSERT_LINE : SCHED_CLEAR_LINE); }
uint8_t namco53_read(void) { return s53.port_o; }
void namco54_chip_select(int state) { sched_set_input(s54.c.line + 1, state ? SCHED_ASSERT_LINE : SCHED_CLEAR_LINE); }
void namco54_write(uint8_t d) { sched_synchronize(cb_54_cmd, d); }

const namco06_chan_t namco51_chan = {namco51_chip_select, namco51_rw, namco51_read, namco51_write};
const namco06_chan_t namco53_chan = {namco53_chip_select, NULL, namco53_read, NULL};
const namco06_chan_t namco54_chan = {namco54_chip_select, NULL, NULL, namco54_write};

uint8_t namco51_port_o(void) { return s51.port_o; }
uint8_t namco51_rw_state(void) { return s51.rw; }
uint8_t namco53_port_o(void) { return s53.port_o; }
uint8_t namco54_cmd(void) { return s54.cmd; }

// ---- lib/sched's side ----------------------------------------------------------------------
NAMCO_HOT int namco_run(int d, int cycles) {
    if (s51.on && s51.c.cpu == d) return n51_run(&s51.m, cycles);
    if (s53.on && s53.c.cpu == d) return n53_run(&s53.m, cycles);
    if (s54.on && s54.c.cpu == d) return n54_run(&s54.m, cycles);
    return cycles;
}
void namco_abort(int d) {
    chip_t *c = chip_of(d);
    if (c) mb88_abort(&c->m);
}
int namco_done(int d) {
    const chip_t *c = chip_of(d);
    return c ? mb88_done(&c->m) : 0;
}
void namco_reset_cpu(int d) {
    chip_t *c = chip_of(d);
    if (c) mb88_reset(&c->m);
}
bool namco_is_cpu(int d) { return chip_of(d) != NULL; }
mb88_t *namco_mcu(int d) {
    chip_t *c = chip_of(d);
    return c ? &c->m : NULL;
}

// ---- the 06XX (namco06.cpp) ------------------------------------------------------------------
typedef struct {
    bool on;
    uint32_t clock;
    int main_cpu, nmi_line, tm;
    uint8_t control;
    bool timer_state, read_stretch;
    namco06_chan_t ch[4];
} n06_t;

static n06_t s06[NAMCO06_MAX];

static void n06_set_nmi(const n06_t *o, int state) {
    if (!sched_suspended(o->main_cpu, SCHED_SUSPEND_HALT | SCHED_SUSPEND_RESET | SCHED_SUSPEND_DISABLE))
        sched_set_input(o->nmi_line, state ? SCHED_ASSERT_LINE : SCHED_CLEAR_LINE);
}

// The timer runs at twice the clock, for the rising and the falling edge;
// timer_state true is the falling edge
static void n06_nmi_generate(int n) {
    n06_t *o = &s06[n];
    o->timer_state = !o->timer_state;
    if (o->timer_state)
        for (int i = 0; i < 4; i++)
            if (o->ch[i].rw) o->ch[i].rw((o->control >> 4) & 1);
    // during reads, the first NMI pulse is suppressed to give the chip a cycle to write
    if (o->timer_state && !o->read_stretch) n06_set_nmi(o, SCHED_ASSERT_LINE);
    else n06_set_nmi(o, SCHED_CLEAR_LINE);
    o->read_stretch = false;
    for (int i = 0; i < 4; i++)
        if (o->ch[i].chip_select) o->ch[i].chip_select(((o->control >> i) & 1) && o->timer_state);
}

uint8_t namco06_data_r(int n) {
    const n06_t *o = &s06[n];
    if (!(o->control & 0x10)) return 0;             // a read in write mode
    uint8_t r = 0xff;
    for (int i = 0; i < 4; i++)
        if (((o->control >> i) & 1) && o->ch[i].read) r &= o->ch[i].read();
    return r;
}

static void n06_write_sync(int param) {
    const n06_t *o = &s06[param >> 8];
    if (o->control & 0x10) return;                  // a write in read mode
    for (int i = 0; i < 4; i++)
        if (((o->control >> i) & 1) && o->ch[i].write) o->ch[i].write((uint8_t)param);
}
void namco06_data_w(int n, uint8_t d) { sched_synchronize(n06_write_sync, n << 8 | d); }

uint8_t namco06_ctrl_r(int n) { return s06[n].control; }
uint8_t namco06_control(int n) { return s06[n].control; }

static void n06_ctrl_sync(int param) {
    n06_t *o = &s06[param >> 8];
    o->control = (uint8_t)param;
    if ((o->control & 0xe0) == 0) {                 // the divider 0: the timer stops
        sched_timer_adjust(o->tm, SCHED_NEVER, param >> 8, SCHED_NEVER);
        o->timer_state = false;
        n06_set_nmi(o, SCHED_CLEAR_LINE);
        for (int i = 0; i < 4; i++)
            if (o->ch[i].chip_select) o->ch[i].chip_select(0);
        return;                                     // (R/W is left as it is)
    }
    if (o->control & 0x10) {                        // a read: NMI cleared now, and suppressed the next clock
        n06_set_nmi(o, SCHED_CLEAR_LINE);
        o->read_stretch = true;
    } else {
        o->read_stretch = false;
    }
    const uint32_t divisor = 1u << ((o->control & 0xe0) >> 5);
    const sched_time_t period = sched_time_div(SCHED_HZ(o->clock / divisor), 2);   // attotime's / rounds
    // to the next falling edge: attotime::from_ticks(ticks + 1, clock) - now
    const sched_time_t now = sched_now();
    const uint64_t k = sched_ticks(now, o->clock) + 1;
    const int64_t secs = (int64_t)(k / o->clock) - (int64_t)sched_epoch();
    const sched_time_t at = secs * SCHED_SEC + (sched_time_t)(k % o->clock) * SCHED_HZ(o->clock);
    sched_time_t delay = at - now;
    if (delay < 0) delay = 0;
    sched_timer_adjust(o->tm, delay, param >> 8, period);
}
void namco06_ctrl_w(int n, uint8_t d) { sched_synchronize(n06_ctrl_sync, n << 8 | d); }

void namco06_init(int n, uint32_t clock, int main_cpu, int nmi_line) {
    n06_t *o = &s06[n];
    memset(o, 0, sizeof *o);
    o->on = true;
    o->clock = clock;
    o->main_cpu = main_cpu;
    o->nmi_line = nmi_line;
    o->tm = sched_timer_alloc(n06_nmi_generate);
}
void namco06_wire(int n, int ch, const namco06_chan_t *c) { s06[n].ch[ch & 3] = *c; }
void namco06_reset(int n) { s06[n].control = 0; }
