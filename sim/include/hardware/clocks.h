// The simulator's stand-in for the pico-sdk's clocks: the plugin's clock is
// whatever it was built for (150 MHz, or cvcart_plugin(... CLOCK 200)), and
// setting it changes nothing here.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { clk_gpout0, clk_gpout1, clk_gpout2, clk_gpout3, clk_ref, clk_sys, clk_peri, clk_hstx, clk_usb, clk_adc } clock_handle_t;
#ifndef CVCART_CLOCK_MHZ
#define SIM_CLOCK_MHZ 150
#else
#define SIM_CLOCK_MHZ CVCART_CLOCK_MHZ
#endif
static inline bool set_sys_clock_khz(uint32_t khz, bool required) { (void)khz; (void)required; return true; }
static inline uint32_t clock_get_hz(clock_handle_t c) {
    return c == clk_sys ? SIM_CLOCK_MHZ * 1000000u : c == clk_usb || c == clk_adc ? 48000000u : 12000000u;
}
