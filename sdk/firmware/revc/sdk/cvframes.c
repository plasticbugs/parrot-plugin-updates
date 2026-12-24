// cvframes.c -- see cvframes.h. The bus loop and the select handling are
// sdplayer.c's Game Boy mode (serve_mega, on_select, settle_select), whose
// comments have the measurements behind them; the power watch and the way
// back to the menu are cvkernel.c's. Its sample counts are for 150 MHz and
// scaled to the plugin's clock (cvclock.h's CVCLOCK_SCALE, and CVCLOCK_PAD
// for the header), so that each check lasts about as long in ns at 200 MHz:
// at 150 MHz they are as they were.
#include "cvframes.h"

#include <stddef.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/busctrl.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"

#include "cvclock.h"
#include "cvhome.h"
#include "../sdplayer/perm.h"
#include "../sdplayer/htrace.h"

#define LED_PIN     PICO_DEFAULT_LED_PIN
#define LED_BIT     (1u << LED_PIN)
#define PINS        (ADDR_MASK | NCART_BIT)
#define OFF_US      50000           // nCART low this long = console off
#define BOOT_US     1000000         // a header read this long after core 1 starts is RESET
#define PARK_US     60000           // RESET: not parked this long after, the BIOS took the title path
#define PARK_GIVE_UP_US 20000000    // ...and reboot into the menu anyway after this
#define CONFIRM     CVCLOCK_SCALE(3)

#define BANK 0x4000
// the list is at CVF_LIST_AT ($9000-$9FFF), in the kernel's 8K: A12 picks its bank
#define LIST_BIT BIT(12)
#define LIST_OFF ((uint32_t)CVF_LIST_AT - 0x8000u)
_Static_assert(CVF_LIST_AT == 0x9000 && CVF_LIST_MAX == 0x1000, "cvfserve.S's bank bit is A12");
static uint8_t fixed_ram[BANK] __attribute__((aligned(4)));     // the kernel
static uint8_t handoff_ram[BANK] __attribute__((aligned(4)));   // handoff.asm, RST 0 past it, in both halves
static uint8_t list_ram[2][BANK] __attribute__((aligned(4)));   // the lists, permuted

#if defined(CVF_CTRL2) && !defined(CVF_SERVE2)
#error "cvframes_controller2() needs cvframes_serve2(): controller 2 is cvfserve.S's"
#endif

#ifdef CVF_SERVE2
// cvfserve.S's loop (cvplugin.cmake: cvframes_serve2()) and what it shares
// with core 0, at the offsets it has for them. rep is the controllers'
// reports by (address - $FF80) >> 4: controller 2's joystick, fires and
// keypad (cvframes_controller2()), a spare, then controller 1's.
typedef struct {
    const uint8_t *volatile ready, *volatile taken;
    volatile uint32_t frames;
    volatile uint8_t rep[8];
    const uint8_t *fixed;
    uint32_t t_serve;
    volatile uint32_t unsel, early, unhdr;  // (unhdr's top bit: UNHDR_ANY)
} cvf_serve_t;
_Static_assert(offsetof(cvf_serve_t, taken) == 4 && offsetof(cvf_serve_t, frames) == 8 && offsetof(cvf_serve_t, rep) == 12 &&
               offsetof(cvf_serve_t, fixed) == 20 && offsetof(cvf_serve_t, t_serve) == 24 && offsetof(cvf_serve_t, unsel) == 28 &&
               offsetof(cvf_serve_t, early) == 32 && offsetof(cvf_serve_t, unhdr) == 36, "cvfserve.S's offsets");
static cvf_serve_t sv = {.rep = {0x0F, 0x03, 0x0F, 0, 0x0F, 0x03, 0x0F, 0}};    // nothing pressed
void cvf_serve2(cvf_serve_t *s);            // returns at RESET
#define UNHDR_ANY 0x80000000u               // the console restarts from RST 0 wherever it is (home_task): any $8000 seen is RESET
#define f_ready  sv.ready
#define f_taken  sv.taken
#define f_rep    (sv.rep + 4)               // controller 1's
#define f_frames sv.frames
static volatile bool to_menu, parked;
#else
static const uint8_t *volatile f_ready, *volatile f_taken;
static volatile uint8_t f_rep[3] = {0x0F, 0x03, 0x0F};
static volatile uint32_t f_frames;
static volatile bool to_menu, parked;
static uint32_t t_serve;
#endif
static ht_unperm_t ht_u;

// ---- core 1 ---------------------------------------------------------------------

#ifndef CVF_SERVE2
// the settled pins of a select, or 0 if it settles on something else
static inline __attribute__((always_inline)) uint32_t settle_select(uint32_t in) {
    uint32_t held = 0;
    // (no CVCLOCK_PAD: the check has to end inside the select's read, and it
    // is long enough as it is, 410 ns at 200 MHz against 453 at 150)
    for (uint32_t i = 0; i < CVCLOCK_SCALE(32) && held < CONFIRM; i++) {
        uint32_t s = sio_hw->gpio_in;
        if ((s & PINS) == (in & PINS)) { held++; continue; }
        if ((s & NCART_BIT) && held && (s & ADDR_MASK) == (in & ADDR_MASK)) return in;   // the read ended
        if ((s & SEL_MASK) != SEL_ADDR) return 0;
        in = s;                            // another select value: still settling
        held = 0;
    }
    return held >= CONFIRM ? in : 0;
}

static inline __attribute__((always_inline)) bool settled(uint32_t in) {
    for (uint32_t i = 0; i < CONFIRM; i++)
        if ((sio_hw->gpio_in & PINS) != (in & PINS)) return false;
    return true;
}

// $FFC0+n: the controller (n < 48), or a frame's start, which takes the
// list published since the last one (f_taken set before f_ready clears, so
// core 0 never writes the bank the console runs), or runs the last again
static inline __attribute__((always_inline)) const uint8_t *frame_select(uint32_t n, const uint8_t *cur) {
    if (n < 48) {
        f_rep[n >> 4] = (uint8_t)(n & 15);
        return cur;
    }
    const uint8_t *b = f_ready;
    if (b) {
        f_taken = b;
        __dmb();
        f_ready = 0;
    } else {
        b = f_taken;
    }
    f_frames = f_frames + 1;
    return b;
}

// a select: switch, then keep serving until the read ends, so each select
// is taken once
static const uint8_t *__scratch_x("serve") __attribute__((noinline)) on_select(uint32_t in, const uint8_t *fixed, const uint8_t *cur) {
    if (!(in = settle_select(in))) return cur;
    cur = frame_select(SELECT_N(in), cur);
    do {
        in = sio_hw->gpio_in;
        const uint8_t *b = in & LIST_BIT ? cur : fixed;
        sio_hw->gpio_out = (uint32_t)b[MEGA_INDEX(in)] << PD_SHIFT | LED_BIT;
    } while ((in & SEL_MASK) == SEL_ADDR);
    return cur;
}

// $8000, settled: the BIOS reading the header. Within a second of starting,
// that is the kernel booting; later, RESET.
static bool __scratch_x("serve") __attribute__((noinline)) on_header(uint32_t in) {
    CVCLOCK_PAD(27);                        // (serve()'s sample to the first in settled(): 27 cycles at 150 MHz)
    if (!settled(in)) return false;
    return timer_hw->timerawl - t_serve > BOOT_US;
}

#endif

// after RESET: handoff.asm in both halves, each settled read traced
// (cvkernel.c's serve_traced, for a bank-indexed image), until the console
// parks (core 0 then reboots into the menu). A read is taken once two samples
// in one turn agree, some 100 ns apart: a Collectorvision Phoenix holds the
// cart's select low for about 280 ns (a Z80: 700), and three turns' samples,
// as this had, never fit in that. The console was parked, unseen, and the
// screen black until PARK_GIVE_UP_US (test/cvshort_sim.py).
static void __attribute__((noinline, noreturn)) __not_in_flash_func(serve_handoff)(void) {
    const uint8_t *img = handoff_ram;
    ht_phase_t *ph = &HTR->ph[HT_Y_RESET];
    uint32_t taken = 0, park_n = 0;         // (taken: the header read that was RESET)
    for (;;) {
        uint32_t in = sio_hw->gpio_in;
        sio_hw->gpio_out = (uint32_t)img[MEGA_INDEX(in)] << PD_SHIFT | LED_BIT;
        uint32_t pins = in & PINS;
        if (pins & NCART_BIT) { taken = ~0u; continue; }
        if (pins == taken) continue;
        CVCLOCK_PAD(16);                    // (the first sample to the second: 16 cycles at 150 MHz)
        if ((sio_hw->gpio_in & PINS) != pins) continue;
        taken = pins;
        uint32_t off = ht_off(&ht_u, pins), t = timer_hw->timerawl;
        if (off == 0) {
            ht_hdr(ph, t, img[0]);
            continue;
        }
        ht_bus(ph, t, off, img[MEGA_INDEX(pins)]);
        if (!ht_park_read(off)) park_n = park_n > 4 ? park_n - 4 : 0;   // (an address still settling can pass for a read)
        else if (++park_n == HT_PARKED) parked = true;
    }
}

#ifdef CVF_SERVE2
static void __attribute__((noreturn, noinline)) __not_in_flash_func(serve)(void) {
    save_and_disable_interrupts();
    sv.fixed = fixed_ram;
    sv.t_serve = timer_hw->timerawl;
    cvf_serve2(&sv);
    // RESET: the handoff, from the next sample on (both headers are 55 AA)
    to_menu = true;
    serve_handoff();
}
#else
static void __scratch_x("serve") __attribute__((noreturn, noinline)) serve(void) {
    save_and_disable_interrupts();
    t_serve = timer_hw->timerawl;
    const uint8_t *fixed = fixed_ram, *cur = f_taken;
    for (;;) {
        uint32_t in = sio_hw->gpio_in;
        const uint8_t *b = in & LIST_BIT ? cur : fixed;
        sio_hw->gpio_out = (uint32_t)b[MEGA_INDEX(in)] << PD_SHIFT | LED_BIT;
        if ((in & SEL_MASK) == SEL_ADDR) cur = on_select(in, fixed, cur);
        else if (!(in & PINS) && on_header(in)) break;
    }
    // RESET: the handoff, from the next sample on (both headers are 55 AA)
    to_menu = true;
    serve_handoff();
}
#endif

// ---- core 0 -----------------------------------------------------------------------

uint32_t cvf_frames(void) { return f_frames; }

void cvf_input(uint8_t *joy, uint8_t *fire, uint8_t *key) {
    *joy = f_rep[0];
    *fire = f_rep[1];
    *key = f_rep[2];
}

#ifdef CVF_CTRL2
void cvf_input2(uint8_t *joy, uint8_t *fire, uint8_t *key) {
    *joy = sv.rep[0];
    *fire = sv.rep[1];
    *key = sv.rep[2];
}
#endif

bool cvf_waiting(void) { return f_ready != 0; }

void cvf_bus_counts(uint32_t *unsel, uint32_t *early, uint32_t *unhdr) {
#ifdef CVF_SERVE2
    *unsel = sv.unsel;
    *early = sv.early;
    *unhdr = sv.unhdr & ~UNHDR_ANY;
#else
    *unsel = *early = *unhdr = 0;
#endif
}

bool cvf_publish(const uint8_t *list, size_t n) {
    if (f_ready || n > CVF_LIST_MAX) return false;
    const uint8_t *taken = f_taken;
    uint8_t *buf = list_ram[0] == taken ? list_ram[1] : list_ram[0];
    for (size_t i = 0; i < n; i++) buf[bindex(LIST_OFF + (uint32_t)i)] = perm_lut[list[i]];
    __dmb();
    f_ready = buf;
    return true;
}

// ---- console power, and back to the menu (cvkernel.c's) --------------------------
static bool driving, console_off;
static uint32_t last_high;
static char note[33];

bool cvf_console_on(void) { return driving; }

const cvl_t *cvf_launch(void) {
    const cvl_t *b = CVL_BLOCK;
    return cvl_ok(b) && b->magic == CVL_LAUNCH ? b : NULL;
}

void cvf_note(const char *s) {
    memset(note, 0, sizeof note);
    if (s) strncpy(note, s, sizeof note - 1);
}

static inline void watch(uint32_t in, uint32_t t) {
    if (!(in & NCART_BIT) && driving && t - last_high > OFF_US)
        for (int i = 0; i < CVCLOCK_SCALE(256) && !(in & NCART_BIT); i++) in = sio_hw->gpio_in;
    if (in & NCART_BIT) {
        last_high = t;
        if (!driving) {
            sio_hw->gpio_oe_set = PD_MASK;
            driving = true;
            ht_mark(to_menu ? HT_Y_RESET : HT_Y_BOOT, t, HM_DRIVE, 0);
        }
    } else if (driving && t - last_high > OFF_US) {
        sio_hw->gpio_oe_clr = PD_MASK;
        driving = false;
        console_off = true;
        ht_mark(to_menu ? HT_Y_RESET : HT_Y_BOOT, t, HM_UNDRIVE, t - last_high);
    }
    bool led = driving || (t >> 19 & 1);
    if (led) sio_hw->gpio_oe_set = LED_BIT;
    else     sio_hw->gpio_oe_clr = LED_BIT;
}

// the menu is the flash's boot image (a watchdog reboot is a normal boot);
// the outputs go off first, so the parked console reads $00 until it's served
// The plugin's exit function runs then, with the watchdog set to
// CVF_EXIT_MS, so the reboot comes whatever it does (handoff.asm waits for
// a title as long as it takes).
static void (*on_exit)(void);
static volatile bool leaving;               // the exit function runs: cvf_task() does nothing
void cvf_on_exit(void (*fn)(void)) { on_exit = fn; }

static void __attribute__((noreturn)) to_menu_now(uint32_t why) {
    multicore_reset_core1();
    ht_mark(HT_Y_RESET, timer_hw->timerawl, HM_REBOOT, why);
    sio_hw->gpio_oe_clr = PD_MASK;
    void (*fn)(void) = on_exit;
    on_exit = NULL;                         // once, whatever it does
    if (fn && why != 4 && !leaving) {       // (4: a fault: nothing more)
        leaving = true;
        watchdog_enable(CVF_EXIT_MS, true); // its time: then a normal boot, into the menu
        fn();
    }
    cvl_t *b = CVL_BLOCK;
    if (cvl_ok(b)) cvl_return(b, note[0] ? note : NULL);
    watchdog_reboot(0, 0, 1);
    for (;;) tight_loop_contents();
}

void cvf_menu_now(void) { to_menu_now(4); }

void cvf_note_now(void) {
    cvl_t *b = CVL_BLOCK;
    if (cvl_ok(b)) cvl_return(b, note[0] ? note : NULL);
}

// ---- back to the menu from the controllers (cvhome.h) ----------------------------------
bool cvpad_held(uint32_t buttons) __attribute__((weak));   // cvpad.c, if the plugin has USB pads
static cvhome_t home;
static bool home_off, home_forced;
static uint32_t t_home;

void cvf_home(bool on) { home_off = !on; }

static void home_task(uint32_t t) {
    if (!t_home) {
        if (home_off) return;
        const uint8_t fire = f_rep[1], key = f_rep[2];  // controller 1, as the kernel last read it (low = pressed)
        const bool held = cvhome_console(!(fire & 1), !(fire & 2), key) || (cvpad_held && cvpad_held(CVHOME_PAD));
        if (!cvhome_step(&home, t, held)) return;
        t_home = t | 1;
        fixed_ram[bindex(CVHOME_NMI - 0x8000)] = perm_lut[0xC7];    // the next NMI restarts the BIOS
        ht_mark(HT_Y_BOOT, t, HM_RESET, 1);
    } else if (!home_forced && t - t_home > CVHOME_FORCE_US) {
        home_forced = true;                 // no NMI: RST 0 wherever it runs; the header stays 55 AA
        for (uint32_t a = 2; a < BANK; a++) fixed_ram[bindex(a)] = perm_lut[0xC7];
    }
#ifdef CVF_SERVE2
    else if (home_forced) {
        // The kernel is gone: the console only goes round from RST 0 to the
        // BIOS and its header read. One too short for the check that keeps a
        // passing $8000 from ending a game (HCONFIRM) can count now. (The
        // loop above has a shorter check, which catches some of them.)
        if (!(sv.unhdr & UNHDR_ANY)) sv.unhdr = UNHDR_ANY;     // (looked at again: core 1 counts in it)
    }
#endif
}

static uint32_t t_menu;
static bool titled;

void cvf_task(uint32_t t) {
    if (leaving) return;                    // (the exit function calls it)
    watch(sio_hw->gpio_in, t);
    if (to_menu && !t_menu) {
        t_menu = t | 1;
        ht_mark(HT_Y_RESET, t, HM_RESET, 0);
    }
    if (console_off) to_menu_now(1);
    if (!t_menu) {
        if (driving) home_task(t);
        return;
    }
    int32_t since = (int32_t)(t - t_menu);
    if (parked) {
        ht_mark(HT_Y_RESET, t, HM_PARKED, 0);
        to_menu_now(2);
    }
    if (!titled && since > PARK_US) {      // it missed the header: the title path reads AA 55 at 252 ms
        titled = true;
        handoff_ram[bindex(0)] = perm_lut[0xAA];
        handoff_ram[bindex(1)] = perm_lut[0x55];
        ht_mark(HT_Y_RESET, t, HM_TITLE_PATH, 0);
    }
    if (since > PARK_GIVE_UP_US) to_menu_now(3);
}

void cvf_start(const cvf_config_t *c) {
    __asm volatile ("cpsie i" ::: "memory"); // as after a reset, whatever the menu's chain left
    for (uint p = 0; p < 15; p++) {         // address lines: plain inputs, driven at 5V
        gpio_init(p);
        gpio_disable_pulls(p);
    }
    gpio_init(NCART_PIN);
    gpio_pull_down(NCART_PIN);              // reads low while U5 is unpowered
    for (uint p = PD_SHIFT; p < PD_SHIFT + 8; p++)
        gpio_init(p);                       // outputs only once watch() sees the console
    gpio_init(LED_PIN);
    // 1.18: the menu's light off. The LED's output enable held off by its
    // override, so watch() lights nothing (and is as it was).
    if (cvl_light_off(CVL_BLOCK))
        hw_set_bits(&io_bank0_hw->io[LED_PIN].ctrl, GPIO_OVERRIDE_LOW << IO_BANK0_GPIO0_CTRL_OEOVER_LSB);
    build_luts();
    memset(fixed_ram, perm_lut[0xC7], sizeof fixed_ram);
    for (uint32_t a = 0; a < c->kernel_len && a < BANK; a++) fixed_ram[bindex(a)] = perm_lut[c->kernel[a]];
    memset(handoff_ram, perm_lut[0xC7], sizeof handoff_ram);
    for (uint32_t a = 0; a < c->handoff_len && a < BANK; a++) handoff_ram[bindex(a)] = perm_lut[c->handoff[a]];
    memset(list_ram, perm_lut[0], sizeof list_ram);   // empty lists: 0 0
    f_taken = list_ram[0];
    f_ready = 0;
    ht_init(false);                         // the menu started it: add this side
    ht_clear(HT_Y_BOOT);
    ht_clear(HT_Y_RESET);
    ht_mark(HT_Y_BOOT, timer_hw->timerawl, HM_MAIN, 0);
    ht_unperm_init(&ht_u, addr_line);
    __dmb();
    // Core 1 answers the console. It goes first on the bus, so core 0 and DMA can't make a byte late.
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_PROC1_BITS;
    while (!(busctrl_hw->priority_ack & BUSCTRL_BUS_PRIORITY_ACK_BITS)) tight_loop_contents();
    multicore_launch_core1(serve);
    ht_mark(HT_Y_BOOT, timer_hw->timerawl, HM_SERVE, 0);
    watch(sio_hw->gpio_in, time_us_32());   // drive the bus now if the console is on
}
