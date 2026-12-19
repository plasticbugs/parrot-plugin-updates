// The models' stand-in for the pico-sdk's watchdog (test/host and the
// simulator): there is none on this computer, so a plugin that feeds it
// carries on (host.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "hardware/structs/watchdog.h"     // watchdog_hw, as the pico-sdk's watchdog.h has it
#ifdef __cplusplus
extern "C" {
#endif
void watchdog_enable(uint32_t delay_ms, bool pause_on_debug);
void watchdog_update(void);
bool watchdog_caused_reboot(void);
#ifdef __cplusplus
}
#endif
