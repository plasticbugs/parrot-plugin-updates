// cvclock.c -- a plugin's system clock (cvclock.h, CLOCK.md). cvcart_plugin
// links it in for CLOCK 200; without CLOCK the plugin runs at the 150 MHz
// the pico-sdk sets, and this file isn't in it.
//
// It runs before main(), right after the pico-sdk's own clock setup, so
// core 1 is not serving yet and nothing has been timed by the old clock:
//
//   1. the flash's SCK divider goes up first, so the flash is never clocked
//      faster than it was at 150 MHz (the datasheet's CLKDIV note: raise it,
//      read through the window, then change the clock);
//   2. the system PLL goes to 200 MHz (1200 MHz / 6), at the regulator's
//      1.10 V as it is (CLOCK.md has why it stays there);
//   3. clk_peri (the SD card's SPI) and clk_hstx go to clk_sys / 2, 100 MHz:
//      both are rated 150 MHz at most, and the card's 25 MHz is then exact.
//
// The PSRAM is set up later by cvpsram_init(), which times itself from
// clock_get_hz(). Going back to the menu is a watchdog reboot, which resets
// the clocks and the PLLs: the menu comes up at 150 MHz again.
#include "cvclock.h"

#include "pico/runtime_init.h"
#include "hardware/clocks.h"
#include "hardware/structs/qmi.h"
#include "hardware/sync.h"

#if CVCART_CLOCK_MHZ != 200
#error "cvclock.c: CLOCK 200 is the one clock it sets (cvplugin.cmake)"
#endif

static void __no_inline_not_in_flash_func(flash_slower)(void) {
    uint32_t t = qmi_hw->m[0].timing;
    uint32_t div = t & QMI_M0_TIMING_CLKDIV_BITS;
    if (!div) div = 256;
    div = (div * CVCART_CLOCK_MHZ + 149) / 150;
    if (div > 255) div = 0;                 // (256)
    qmi_hw->m[0].timing = (t & ~QMI_M0_TIMING_CLKDIV_BITS) | div << QMI_M0_TIMING_CLKDIV_LSB;
    (void)*(const volatile uint32_t *)XIP_NOCACHE_NOALLOC_BASE;
    __dsb();
}

static void cvclock_init(void) {
    flash_slower();
    set_sys_clock_khz(CVCART_CLOCK_MHZ * 1000, true);
    clock_configure_int_divider(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,
                                CVCART_CLOCK_MHZ * MHZ, 2);
    clock_configure_int_divider(clk_hstx, 0, CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS,
                                CVCART_CLOCK_MHZ * MHZ, 2);
}
// just after the pico-sdk's clocks (PICO_RUNTIME_INIT_CLOCKS, "00500")
PICO_RUNTIME_INIT_FUNC_HW(cvclock_init, "00501");
