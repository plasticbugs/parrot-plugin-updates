// The Mac's stand-in for the pico-sdk's pico.h: its types and the section
// macros, which put code in RAM on the cart and mean nothing here. (Emulator
// cores include it for __not_in_flash_func.)
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef unsigned int uint;
#ifndef __not_in_flash
#define __not_in_flash(group)
#endif
#ifndef __not_in_flash_func
#define __not_in_flash_func(f) f
#endif
#ifndef __no_inline_not_in_flash_func
#define __no_inline_not_in_flash_func(f) f
#endif
#ifndef __time_critical_func
#define __time_critical_func(f) f
#endif
#ifndef __scratch_x
#define __scratch_x(group)
#endif
#ifndef __scratch_y
#define __scratch_y(group)
#endif
#ifndef __in_flash
#define __in_flash(group)
#endif
