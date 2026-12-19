// mamevg.h -- MAME 0.288's own avgdvg.cpp, built with the shim, behind a C
// interface: the proof runs it beside lib/avgdvg on the same memory and
// compares what the two do (README.md "How it was proven").
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct mamevg mamevg_t;
typedef struct {
    uint8_t (*rd)(void *u, uint32_t addr);
    uint16_t (*rd16)(void *u, uint32_t addr);
    void (*timer)(void *u, int which, int64_t delay, int param);
    void (*point)(void *u, int x, int y, uint32_t color, int intensity);
    void (*clear)(void *u);
    uint32_t (*rand)(void *u);
    void *u;
} mamevg_io_t;
// type: AVGDVG_DVG .. AVGDVG_BZONE (avgdvg.h's numbers)
mamevg_t *mamevg_new(int type, const uint8_t *prom, uint8_t *colorram, uint16_t *colorram16, uint8_t *bank,
                     uint32_t membase, int min_x, int max_x, int min_y, int max_y, const mamevg_io_t *io);
void mamevg_go(mamevg_t *m);
void mamevg_reset(mamevg_t *m);
int mamevg_done(mamevg_t *m);
void mamevg_run_timer(mamevg_t *m);
void mamevg_halt_timer(mamevg_t *m, int param);
void mamevg_flip(mamevg_t *m, int x, int y);
// the points not yet flushed: how many, and one (x, y, color, intensity, arg1, arg2, status)
int mamevg_nvect(mamevg_t *m);
void mamevg_vect(mamevg_t *m, int i, int32_t out[7]);
#ifdef __cplusplus
}
#endif
