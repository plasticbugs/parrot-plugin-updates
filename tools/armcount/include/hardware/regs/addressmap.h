// SPDX-License-Identifier: MIT
// tools/armcount/include/hardware/regs/addressmap.h -- the two addresses
// of the pico-sdk's RP2350 address map that the SDK's cvpsram.h needs, so a
// bench can include cvpsram.h without the pico-sdk (build.sh puts this
// folder on the include path after the bench's own options, so a real
// pico-sdk given there wins). armcount.py maps the PSRAM at both:
// CVPSRAM_CACHED is 0x11000000 and CVPSRAM_UNCACHED 0x15000000.
#pragma once
#ifndef XIP_BASE
#define XIP_BASE 0x10000000u
#endif
#ifndef XIP_NOCACHE_NOALLOC_BASE
#define XIP_NOCACHE_NOALLOC_BASE 0x14000000u
#endif
