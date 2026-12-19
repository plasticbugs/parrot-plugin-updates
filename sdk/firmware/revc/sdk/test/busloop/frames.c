// The smallest frame plugin: the kernel, an empty list a frame. For the
// simulators (cvframes_sim.py), which run core 1's loop from frames.elf.
#include "pico/stdlib.h"

#include "cvframes.h"
#include "gbkernel.h"
#include "handoff.h"

int main(void) {
    static const cvf_config_t cfg = {gbkernel_bin, GBKERNEL_BIN_LEN, handoff_bin, HANDOFF_BIN_LEN};
    static const uint8_t list[2] = {0, 0};
    cvf_start(&cfg);
    for (;;) {
        cvf_task(time_us_32());
        cvf_publish(list, sizeof list);
    }
}
