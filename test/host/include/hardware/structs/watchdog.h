// The models' stand-in for the watchdog's registers: a plugin that asks
// whether the watchdog is on (watchdog_hw->ctrl) is told what
// watchdog_enable() set (host.c). There is no watchdog to bite.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    volatile uint32_t ctrl, load, reason, scratch[8], tick;
} watchdog_hw_t;
extern watchdog_hw_t host_watchdog_hw;
#ifdef __cplusplus
}
#endif
#define watchdog_hw (&host_watchdog_hw)
#define WATCHDOG_CTRL_ENABLE_BITS 0x40000000u
