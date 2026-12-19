// shim/screen.h -- see emu.h
#pragma once
struct rectangle { int min_x, max_x, min_y, max_y; };
class screen_device {
public:
    rectangle m_visarea;
    const rectangle &visible_area() const { return m_visarea; }
};
