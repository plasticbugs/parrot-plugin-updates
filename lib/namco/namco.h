// license:BSD-3-Clause
// copyright-holders:Mike Harris, Aaron Giles
//
// namco.h -- Namco's custom I/O chips of the three-Z80 boards (Galaga,
// Dig Dug, Xevious, Bosconian, Pole Position) as MAME 0.288 runs them, on
// lib/sched and lib/mb88:
//
//   06XX  the main CPU's bus to the others: its NMI timer, chip selects
//         and read/write line (namco06.cpp)
//   51XX  the inputs and coins, an MB8843 (namco51.cpp)
//   53XX  the DIP switches (Dig Dug, Pole Position), an MB8843 (namco53.cpp)
//   54XX  the noise sounds' controller, an MB8844 (namco54.cpp)
//
// The chips' programs come from the user's MAME set (51xx.bin, 53xx.bin,
// 54xx.bin, 1K each). Each chip is wired as MAME's device wires it; the
// board says where its pins go (README.md). A board has at most one of
// each MCU and two 06XXs (Bosconian's).
//
// It needs lib/sched: the board's .c file includes sched/sched.c with
// SCHED_RUN and the rest sending the chips' CPUs to namco_run and the
// rest, and calls the init functions after sched_init. Build namco.c with
// the board (it isn't a template).
//
// Ported from MAME 0.288 by the Parrot Cart contributors, from the Galaga
// plugin's board. MAME's license is BSD-3-Clause (LICENSE).
#ifndef NAMCO_H
#define NAMCO_H
#include <stdbool.h>
#include <stdint.h>

#include "mb88/mb88.h"

// ---- the 06XX ------------------------------------------------------------------------------
// A channel's four pins, MAME's devcb: NULL for one not wired.
typedef struct {
    void (*chip_select)(int state);     // the chip's /CS (its IRQ pin)
    void (*rw)(int state);              // the R/W line, 1 a read
    uint8_t (*read)(void);              // a read of the data bus (not wired: 0xff)
    void (*write)(uint8_t d);           // a write
} namco06_chan_t;

#define NAMCO06_MAX 2
// n: 0 or 1; clock: the 06XX's (MASTER/6/64, 48 kHz on these boards);
// main_cpu and nmi_line: the main CPU's lib/sched CPU and its NMI line.
// Allocates its timer. Call namco06_reset at the machine's reset.
void namco06_init(int n, uint32_t clock, int main_cpu, int nmi_line);
void namco06_wire(int n, int ch, const namco06_chan_t *c);   // channel ch (0-3)
void namco06_reset(int n);              // device_reset: the control register to 0
uint8_t namco06_data_r(int n);          // the main CPU's bus: data at 7000-70ff
void namco06_data_w(int n, uint8_t d);
uint8_t namco06_ctrl_r(int n);          // and control at 7100
void namco06_ctrl_w(int n, uint8_t d);
uint8_t namco06_control(int n);         // the control register, for a dump

// the chips' channels as MAME's drivers wire them
extern const namco06_chan_t namco51_chan, namco53_chan, namco54_chan;

// ---- the MCUs ------------------------------------------------------------------------------
// What each chip's init takes. cpu: its lib/sched CPU (sched_cpu is done
// here); line: the first of its lib/sched lines, NAMCO_LINES of them
// (RESET, IRQ and, on the 51XX, TC: sched_line is done here); clock: the
// chip's (1.536 MHz on these boards).
#define NAMCO_LINES 3
typedef struct {
    const uint8_t *rom;                 // the chip's program, 1K
    int cpu, line;
    uint32_t clock;
    uint8_t (*in)(int n);               // 51XX, 53XX: input n (0-3), 4 bits (NULL: 0)
    uint8_t (*k)(void);                 // 53XX: the K port, 4 bits (Dig Dug's mode latch; NULL: 0)
    void (*out)(uint8_t d);             // 51XX, 53XX: the P port (coin counters, lamps; NULL: nothing)
    void (*sound)(int ch, uint8_t v);   // 54XX: its three outputs, 4 bits each: 0 and 1 the O
                                        // port's halves, 2 R1 (NULL: nothing)
} namco_cfg_t;

void namco51_init(const namco_cfg_t *c);
void namco53_init(const namco_cfg_t *c);
void namco54_init(const namco_cfg_t *c);

// the pins the board drives (MAME's device functions)
void namco51_reset_w(int state);        // RESET, active low: 0 holds the chip in reset
void namco51_vblank(int state);         // the screen's VBLANK, inverted to TC
void namco53_reset_w(int state);
void namco54_reset_w(int state);

// the 06XX's side of each chip (in namco51_chan and the rest)
void namco51_chip_select(int state);
void namco51_rw(int state);
uint8_t namco51_read(void);
void namco51_write(uint8_t d);
void namco53_chip_select(int state);
uint8_t namco53_read(void);
void namco54_chip_select(int state);
void namco54_write(uint8_t d);

// lib/sched's CPU interface for the chips' CPUs (d is the cpu a chip was given)
int namco_run(int d, int cycles);
void namco_abort(int d);
int namco_done(int d);
void namco_reset_cpu(int d);            // device_reset of the chip's MB88
bool namco_is_cpu(int d);               // d is one of the chips'

// the chips' state, for a dump or a trace
mb88_t *namco_mcu(int d);               // the chip's MB88 (registers, RAM)
uint8_t namco51_port_o(void);           // m_portO (read() returns it)
uint8_t namco51_rw_state(void);         // m_rw
uint8_t namco53_port_o(void);
uint8_t namco54_cmd(void);              // m_latched_cmd

// Built with NAMCO_TRACE: called before each of the chips' instructions.
extern void (*namco_trace)(int d, const mb88_t *m);

// The 51XX's wait for its timer is taken whole turns at a time when its
// program is the one in MAME's sets (README.md); NAMCO_NO_IDLE builds it
// without. The turns taken so far:
extern uint32_t namco_idle_turns;

#endif
