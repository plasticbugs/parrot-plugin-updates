// SPDX-License-Identifier: MIT
// tools/armcount/host/cvpsram.h -- host.sh's stand-in for the SDK's
// cvpsram.h: the PSRAM is 8 MB of this computer's memory, so a bench that
// reads it builds and runs here too. (On the M33, build.sh gives the
// bench the SDK's own cvpsram.h, at 0x11000000 as on the cart.) A bench
// that wants a file in it reads the file there itself; armcount.py's
// --load 0x11000000=FILE is the M33's.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define CVPSRAM_SIZE 0x00800000u
__attribute__((weak)) uint8_t bench_psram[CVPSRAM_SIZE];   // (weak: one array, whichever files include this)
#define CVPSRAM_CACHED   (bench_psram)
#define CVPSRAM_UNCACHED ((volatile uint32_t *)(void *)bench_psram)

bool cvpsram_init(void);
const uint8_t *cvpsram_id(void);
