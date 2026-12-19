// cvclock.h -- the system clock a plugin runs at, and the bus loops' counts
// for it (CLOCK.md).
//
// A plugin runs at 150 MHz unless its CMakeLists.txt says otherwise:
//
//   cvcart_plugin(myplugin ID ... CLOCK 200)
//
// which defines CVCART_CLOCK_MHZ=200 and links cvclock.c, which sets the
// clock before main() (and so before core 1 starts serving). The menu
// always runs at 150 MHz: going back to it is a watchdog reboot, which
// resets the clocks and the PLLs.
//
// Core 1's bus loops (cvfserve.S, cvframes.c, cvkernel.c) count cycles and
// samples of the pins as time. They are timed for CVCART_BUS_MHZ, which is
// CVCART_CLOCK_MHZ unless a test sets it (test/busloop builds the loops for
// 250 MHz too, for the simulators). At 150 MHz every count is what it has
// always been, to the instruction.
#pragma once

#ifndef CVCART_CLOCK_MHZ
#define CVCART_CLOCK_MHZ 150
#endif
#if CVCART_CLOCK_MHZ != 150 && CVCART_CLOCK_MHZ != 200
#error "cvclock.h: a plugin runs at 150 or 200 MHz (CLOCK.md)"
#endif
#ifndef CVCART_BUS_MHZ
#define CVCART_BUS_MHZ CVCART_CLOCK_MHZ
#endif

#if CVCART_BUS_MHZ < 150 || CVCART_BUS_MHZ > 250
#error "cvclock.h: the bus loops are timed for 150 to 250 MHz"
#endif

// n samples (or cycles) at 150 MHz: as many at CVCART_BUS_MHZ as last at
// least as long. n at 150 MHz, 4/3 n at 200 (rounded up).
#define CVCLOCK_SCALE(n) (((n) * CVCART_BUS_MHZ + 149) / 150)

#ifndef __ASSEMBLER__
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// the clock the plugin was built for, in MHz (clock_get_hz(clk_sys) says
// what it is)
static inline uint32_t cvclock_mhz(void) { return CVCART_CLOCK_MHZ; }

// CVCLOCK_PAD(c), at the start of a check in a C loop: c is the cycles at
// 150 MHz from the sample that started the check to its first one, and the
// nops make them last as long at CVCART_BUS_MHZ. With CVCLOCK_SCALE's count
// after it, the whole check is then at least as long as at 150 MHz. At
// 150 MHz it is nothing at all.
#if CVCART_BUS_MHZ == 150
#define CVCLOCK_PAD(c) ((void)0)
#else
#define CVCLOCK_PAD(c) __asm volatile(".rept %c0\n\tnop\n\t.endr" :: "i"(CVCLOCK_SCALE(c) - (c)))
#endif

#ifdef __cplusplus
}
#endif
#endif
