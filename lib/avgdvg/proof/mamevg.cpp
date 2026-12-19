// mamevg.cpp -- builds MAME 0.288's src/devices/video/avgdvg.cpp (from
// MAME_SRC, not copied here) with the shim, and gives it mamevg.h's C
// interface. For the proof only: the Mac, never the cart.
#include "emu.h"
#define protected public
#define private public
#include "avgdvg.cpp"
#undef protected
#undef private
#include "mamevg.h"

struct mamevg {
    avgdvg_device_base *dev;
    vector_device vec;
    address_space space;
    mamevg_io_t io;
};

extern "C" mamevg_t *mamevg_new(int type, const uint8_t *prom, uint8_t *colorram, uint16_t *colorram16, uint8_t *bank,
                                uint32_t membase, int min_x, int max_x, int min_y, int max_y, const mamevg_io_t *io) {
    machine_config mc;
    mamevg_t *m = new mamevg_t;
    m->io = *io;
    avgdvg_device_base *d = nullptr;
    switch (type) {
    case 0: d = new dvg_device(mc, "dvg", nullptr, 0); break;
    case 1: d = new avg_device(mc, "avg", nullptr, 0); break;
    case 2: { auto *t = new avg_tempest_device(mc, "avg", nullptr, 0); t->m_colorram.m_target = colorram; d = t; break; }
    case 3: { auto *t = new avg_mhavoc_device(mc, "avg", nullptr, 0); t->m_colorram.m_target = colorram; t->m_bank_region.m_target = bank; d = t; break; }
    case 4: d = new avg_starwars_device(mc, "avg", nullptr, 0); break;
    case 5: { auto *t = new avg_quantum_device(mc, "avg", nullptr, 0); t->m_colorram.m_target = colorram16; d = t; break; }
    default: d = new avg_bzone_device(mc, "avg", nullptr, 0); break;
    }
    m->dev = d;
    m->vec.m_screen.m_visarea = rectangle{ min_x, max_x, min_y, max_y };
    m->vec.point = [m](int x, int y, rgb_t c, int i) { if (m->io.point) m->io.point(m->io.u, x, y, u32(c), i); };
    m->vec.clear = [m]() { if (m->io.clear) m->io.clear(m->io.u); };
    m->space.rd = [m](offs_t a) { return m->io.rd(m->io.u, a); };
    m->space.rd16 = [m](offs_t a) { return m->io.rd16 ? m->io.rd16(m->io.u, a) : u16(0); };
    d->m_machine.rand_cb = [m]() { return m->io.rand ? m->io.rand(m->io.u) : 0u; };
    d->m_vector.m_target = &m->vec;
    d->m_memspace.m_target = &m->space;
    d->m_membase = membase;
    d->m_prom.m_target = const_cast<uint8_t *>(prom);
    d->device_start();
    d->m_vg_run_timer->on_adjust = [m](s64 t, s32 p) { if (m->io.timer) m->io.timer(m->io.u, 0, t, p); };
    d->m_vg_halt_timer->on_adjust = [m](s64 t, s32 p) { if (m->io.timer) m->io.timer(m->io.u, 1, t, p); };
    return m;
}
extern "C" void mamevg_go(mamevg_t *m) { m->dev->go_w(0); }
extern "C" void mamevg_reset(mamevg_t *m) { m->dev->reset_w(0); }
extern "C" int mamevg_done(mamevg_t *m) { return m->dev->done_r(); }
extern "C" void mamevg_run_timer(mamevg_t *m) { m->dev->m_vg_run_timer->cb(0); }
extern "C" void mamevg_halt_timer(mamevg_t *m, int param) { m->dev->m_vg_halt_timer->cb(param); }
extern "C" void mamevg_flip(mamevg_t *m, int x, int y) { m->dev->set_flip_x(x); m->dev->set_flip_y(y); }
extern "C" int mamevg_nvect(mamevg_t *m) { return m->dev->m_nvect; }
extern "C" void mamevg_vect(mamevg_t *m, int i, int32_t out[7]) {
    const auto &e = m->dev->m_vectbuf[i];
    out[0] = e.x; out[1] = e.y; out[2] = int32_t(u32(e.color)); out[3] = e.intensity;
    out[4] = e.arg1; out[5] = e.arg2; out[6] = e.status;
}
