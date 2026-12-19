// scfit.c -- see scfit.h.
#include "scfit.h"

#include <string.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define SCFIT_HOT __attribute__((section(".time_critical.scfit")))
#else
#define SCFIT_HOT
#endif

// ---- sprites at half size ---------------------------------------------------------------
void scfit_sprite_half(const uint8_t *src, int sstride, int w, int h, uint8_t *dst, int dstride) {
    for (int y = 0; y < h / 2; y++) {
        const uint8_t *a = src + 2 * y * sstride, *b = a + sstride;
        for (int x = 0; x < w / 2; x++)
            dst[y * dstride + x] = scfit_half4(a[2 * x], a[2 * x + 1], b[2 * x], b[2 * x + 1]);
    }
}

void scfit_sprite_half2(const uint8_t *src, int sstride, int w, int h, uint16_t *dst) {
    const int words = w / 16;
    for (int y = 0; y < h / 2; y++) {
        const uint8_t *a = src + 2 * y * sstride, *b = a + sstride;
        for (int k = 0; k < words; k++) {
            unsigned row = 0;
            for (int i = 0; i < 8; i++) {
                const int x = 2 * (8 * k + i);
                row |= (unsigned)(scfit_half4(a[x], a[x + 1], b[x], b[x + 1]) & 3) << (2 * i);
            }
            dst[y * words + k] = (uint16_t)row;
        }
    }
}

// ---- a picture squeezed to fewer lines -----------------------------------------------------
int scfit_squeeze_init(scfit_squeeze_t *q, int src_h, int out_h, int top, int bottom) {
    if (out_h < 1 || out_h > 256 || top < 0 || bottom < 0 || top + bottom > out_h || top + bottom > src_h) return 0;
    const int mid_n = src_h - top - bottom, mid_m = out_h - top - bottom;
    memset(q, 0, sizeof *q);
    if (mid_m ? !scalen_map(&q->mid, mid_n, mid_m) : mid_n != 0) return 0;
    q->src_h = src_h;
    q->out_h = out_h;
    q->top = top;
    q->bottom = bottom;
    // each band's source lines: from the least any of its lines reads to the most
    q->bands = (out_h + 7) / 8;
    for (int b = 0; b < q->bands; b++) {
        int lo = src_h, hi = 0;
        for (int r = 8 * b; r < 8 * b + 8 && r < out_h; r++) {
            int l, h;
            scfit_squeeze_src(q, r, &l, &h);
            if (l < lo) lo = l;
            if (h > hi) hi = h;
        }
        q->band_lo[b] = (uint16_t)lo;
        q->band_hi[b] = (uint16_t)hi;
    }
    return 1;
}

void scfit_squeeze_src(const scfit_squeeze_t *q, int r, int *lo, int *hi) {
    if (r < q->top) {
        *lo = *hi = r;
    } else if (r >= q->out_h - q->bottom) {
        *lo = *hi = q->src_h - (q->out_h - r);
    } else {
        // scalen_row on the middle alone: a kept line reads only itself, a
        // pair its two and the lines either side within the middle
        const int k = r - q->top, y = q->mid.pos[k], n = q->mid.n;
        if (!q->mid.pair[k]) {
            *lo = *hi = q->top + y;
        } else {
            *lo = q->top + (y > 0 ? y - 1 : y);
            *hi = q->top + (y + 2 < n ? y + 2 : y + 1);
        }
    }
}

SCFIT_HOT void scfit_squeeze_row(const scfit_squeeze_t *q, const uint8_t *src, int sstride, int w, int r, uint8_t *line) {
    if (r < q->top)
        memcpy(line, src + r * sstride, (size_t)w);
    else if (r >= q->out_h - q->bottom)
        memcpy(line, src + (q->src_h - (q->out_h - r)) * sstride, (size_t)w);
    else
        scalen_row(src + q->top * sstride, sstride, w, q->mid.n, &q->mid, r - q->top, line);
}

uint32_t scfit_squeeze_bands(const scfit_squeeze_t *q, const uint8_t *changed) {
    uint32_t bands = 0;
    for (int b = 0; b < q->bands; b++)
        for (int y = q->band_lo[b]; y <= q->band_hi[b]; y++)
            if (changed[y]) {
                bands |= 1u << b;
                break;
            }
    return bands;
}

// ---- a band at a time, from a window ------------------------------------------------------
int scfit_squeeze_window(const scfit_squeeze_t *q) {
    int most = 0;
    for (int b = 0; b < q->bands; b++)
        if (q->band_hi[b] - q->band_lo[b] + 1 > most) most = q->band_hi[b] - q->band_lo[b] + 1;
    return most;
}

int scfit_window_to_band(const scfit_squeeze_t *q, int b, uint8_t *win, int sstride, int cap, int *lo, int *n) {
    const int first = q->band_lo[b];
    if (q->band_hi[b] - first + 1 > cap) return -1;
    if (*n <= 0 || *lo > first || *lo + *n <= first) {
        *lo = first;
        *n = 0;
        return first;
    }
    const int kept = *lo + *n - first;
    if (first > *lo) memmove(win, win + (size_t)(first - *lo) * (size_t)sstride, (size_t)kept * (size_t)sstride);
    *lo = first;
    *n = kept;
    return first + kept;
}

SCFIT_HOT int scfit_squeeze_row_win(const scfit_squeeze_t *q, const uint8_t *win, int sstride, int w, int lo, int n,
                                    int r, uint8_t *line) {
    int l, h;
    scfit_squeeze_src(q, r, &l, &h);
    if (l < lo || h > lo + n - 1) return 0;
#define LINE(y) (win + (size_t)((y) - lo) * (size_t)sstride)
    if (r < q->top) {
        memcpy(line, LINE(r), (size_t)w);
    } else if (r >= q->out_h - q->bottom) {
        memcpy(line, LINE(q->src_h - (q->out_h - r)), (size_t)w);
    } else {
        // the middle as a picture of its own, as scfit_squeeze_row has it
        const int k = r - q->top, y = q->top + q->mid.pos[k], last = q->top + q->mid.n - 1;
        if (!q->mid.pair[k])
            memcpy(line, LINE(y), (size_t)w);
        else
            scalen_pair_row(y > q->top ? LINE(y - 1) : NULL, LINE(y), LINE(y + 1), y + 2 <= last ? LINE(y + 2) : NULL, w,
                            line);
    }
#undef LINE
    return 1;
}

// ---- a score line narrowed -------------------------------------------------------------
int scfit_hud_map(int16_t *map, int out_w, const scfit_span_t *spans, int n, int margin) {
    int total = 0;
    for (int i = 0; i < n; i++) total += spans[i].w;
    const int room = out_w - 2 * margin;
    if (n < 1 || margin < 0 || total > room) return 0;
    for (int x = 0; x < out_w; x++) map[x] = -1;
    const int spare = room - total;
    int x = n == 1 ? margin + spare / 2 : margin;
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < spans[i].w; j++) map[x + j] = (int16_t)(spans[i].x + j);
        x += spans[i].w;
        if (i < n - 1) x += spare * (i + 1) / (n - 1) - spare * i / (n - 1);
    }
    return 1;
}
