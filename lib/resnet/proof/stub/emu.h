// emu.h -- just enough of MAME's core for src/emu/video/resnet.cpp to
// build on its own (lib/resnet/proof/prove.sh)
#pragma once
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;

class rgb_t {
public:
    constexpr rgb_t() : m_v(0) {}
    constexpr rgb_t(u8 r, u8 g, u8 b) : m_v(0xff000000u | u32(r) << 16 | u32(g) << 8 | b) {}
    u32 m_v;
};

[[noreturn]] inline void fatalerror(const char *format, ...) {
    std::fprintf(stderr, "fatalerror: %s", format);
    std::abort();
}
template <typename... T> inline void osd_printf_info(const char *, T &&...) {}
