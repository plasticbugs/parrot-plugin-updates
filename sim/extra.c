// extra.c -- what only the simulator answers: the frame kernel's way back
// to the menu after a fault, the chip's pins that emulator plugins read, and
// the free RAM past .bss. (The heap's figures, the watchdog, cvd_stack() and
// cvxip_fast() were here, and are test/host/host.c's now, for both.)
#include "sim.h"

#include <stdbool.h>
#include <stdint.h>

#include "cvframes.h"
#include "hardware/structs/sio.h"

// the RAM a plugin takes from the linker's __bss_end__ to the launch block
// (sim/CMakeLists.txt makes the plugin's __bss_end__ this): as much as
// host.c's cvheap_free() says. A plugin gives its end for it as a --define, since the
// launch block's address isn't one on this computer:
//   --define 'GB_FREE_END=(__bss_end__ + SIM_FREE_RAM)'
#if defined(_MSC_VER) && !defined(__clang__)
__declspec(align(16)) uint8_t sim_free_ram[SIM_FREE_RAM];
#else
_Alignas(16) uint8_t sim_free_ram[SIM_FREE_RAM];
#endif

sio_hw_t sim_sio_hw;

void cvf_menu_now(void) {
    model_end();
    for (;;) {}
}
