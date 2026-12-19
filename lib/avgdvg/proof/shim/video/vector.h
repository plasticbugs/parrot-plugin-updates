// shim/video/vector.h -- see ../emu.h
#pragma once
#include "emu.h"
#include "screen.h"
class vector_device {
public:
    template <typename T> static constexpr rgb_t color111(T c) { return rgb_t(pal1bit(c >> 2), pal1bit(c >> 1), pal1bit(c >> 0)); }
    std::function<void(int, int, rgb_t, int)> point;
    std::function<void()> clear;
    void add_point(int x, int y, rgb_t color, int intensity) { point(x, y, color, intensity); }
    void clear_list() { clear(); }
    bool started() const { return true; }
    screen_device &screen() { return m_screen; }
    screen_device m_screen;
};
