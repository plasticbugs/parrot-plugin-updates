// shim/emu.h -- just enough of MAME's emu.h to build MAME 0.288's own
// src/devices/video/avgdvg.cpp outside MAME, for the proof (mamevg.cpp).
// Not MAME: a stand-in for the few framework pieces avgdvg.cpp uses.
#pragma once
#include <cstdint>
#include <cstddef>
#include <functional>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef uint32_t offs_t;
#define ATTR_COLD

template <typename T> constexpr T BIT(T x, int n) noexcept { return (x >> n) & T(1); }
template <int B, typename T, typename... U> T bitswap(T val, U... b) noexcept {
    const int bits[] = { int(b)... };
    T r = 0;
    for (int i = 0; i < B; i++) r = T((r << 1) | ((val >> bits[i]) & 1));
    return r;
}
constexpr u8 pal1bit(u8 bits) { return (bits & 1) ? 0xff : 0x00; }

class rgb_t {
public:
    constexpr rgb_t() : m_data(0) {}
    constexpr rgb_t(u32 data) : m_data(data) {}
    constexpr rgb_t(u8 r, u8 g, u8 b) : m_data((255u << 24) | (u32(r) << 16) | (u32(g) << 8) | b) {}
    constexpr operator u32() const { return m_data; }
private:
    u32 m_data;
};

struct attotime {
    s64 as = 0;
    static attotime from_hz(int hz) { attotime t; t.as = 1000000000000000000LL / hz; return t; }
    attotime operator*(u32 n) const { attotime t; t.as = as * s64(n); return t; }
    static const attotime zero;
};
inline const attotime attotime::zero = attotime();

struct emu_timer {
    std::function<void(s32)> cb;
    std::function<void(s64, s32)> on_adjust;     // the harness's
    void adjust(attotime t, s32 param = 0) { if (on_adjust) on_adjust(t.as, param); }
};

struct machine_config {};
typedef int device_type;
#define DECLARE_DEVICE_TYPE(Type, Class) extern const device_type Type;
#define DEFINE_DEVICE_TYPE(Type, Class, Short, Full) const device_type Type = 0;
#define FUNC(x) &x
#define NAME(x) x
#define TIMER_CALLBACK_MEMBER(name) void name(s32 param)
#define DEVICE_SELF ""
struct device_missing_dependencies {};

struct running_machine {
    std::function<u32()> rand_cb;
    u32 rand() { return rand_cb ? rand_cb() : 0; }
    struct side_effects { };
    side_effects disable_side_effects() { return side_effects(); }
};

class device_t {
public:
    device_t(const machine_config &, device_type, const char *, device_t *, u32 clock) : m_clock(clock) {}
    virtual ~device_t() = default;
    running_machine &machine() { return m_machine; }
    u32 clock() const { return m_clock; }
    bool started() const { return true; }
    template <typename T> void save_item(T &&) {}
    template <typename T> emu_timer *timer_alloc(void (T::*fn)(s32), T *obj) {
        emu_timer *t = new emu_timer;
        t->cb = [obj, fn](s32 p) { (obj->*fn)(p); };
        return t;
    }
    virtual void device_start() {}
    running_machine m_machine;
private:
    u32 m_clock;
};

struct finder_base { static constexpr const char *DUMMY_TAG = "dummy"; };

template <typename T> class required_device {
public:
    required_device(device_t &, const char *) {}
    template <typename U> void set_tag(U &&) {}
    T *operator->() const { return m_target; }
    T *m_target = nullptr;                        // the harness's
};

class address_space {
public:
    std::function<u8(offs_t)> rd;
    std::function<u16(offs_t)> rd16;
    u8 read_byte(offs_t a) { return rd(a); }
    u16 read_word(offs_t a) { return rd16(a); }
};
class required_address_space {
public:
    required_address_space(device_t &, const char *, int) {}
    template <typename U> void set_tag(U &&, int) {}
    address_space *operator->() const { return m_target; }
    address_space *m_target = nullptr;
};

template <typename T> class required_region_ptr {
public:
    required_region_ptr(device_t &, const char *) {}
    T &operator[](size_t i) const { return m_target[i]; }
    T *m_target = nullptr;
};
template <typename T> class required_shared_ptr {
public:
    required_shared_ptr(device_t &, const char *) {}
    T &operator[](size_t i) const { return m_target[i]; }
    T *m_target = nullptr;
};
