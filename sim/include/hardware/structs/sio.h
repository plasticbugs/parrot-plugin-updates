// The simulator's stand-in for the SIO's GPIO registers. The simulator has
// no bus, so the pins read 0 and writes go nowhere (sim/extra.c): a plugin
// that watches the pins itself, to see the console read its list, sees
// nothing to measure.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    volatile uint32_t cpuid, gpio_in, gpio_hi_in, gpio_out, gpio_hi_out, gpio_set, gpio_hi_set, gpio_clr,
        gpio_hi_clr, gpio_togl, gpio_hi_togl, gpio_oe, gpio_hi_oe, gpio_oe_set, gpio_hi_oe_set, gpio_oe_clr,
        gpio_hi_oe_clr;
} sio_hw_t;
extern sio_hw_t sim_sio_hw;
#ifdef __cplusplus
}
#endif
#define sio_hw (&sim_sio_hw)
