// The smallest screen plugin: PSG Synth's kernel and nothing on it. For the
// simulators (cvkernel_sim.py), which run core 1's loop from screen.elf.
#include "pico/stdlib.h"

#include "cvkernel.h"
#include "handoff.h"
#include "rom_image.h"

int main(void) {
    static const cvk_config_t cfg = {rom_image, addr_line, data_bit, handoff_bin, HANDOFF_BIN_LEN};
    cvk_start(&cfg);
    for (;;) cvk_task(time_us_32());
}
