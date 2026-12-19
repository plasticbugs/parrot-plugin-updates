// lib/arcade's smoke test (lib/test.sh): the lists' costs and contents by
// the frame kernel's rules (as test/host/host.c checks them), the
// picture's lists bringing a model of the console's video RAM to the
// picture, the samples' spacing, the DAC's bytes, the ROMs from loose
// files and zips, the run loop's VBLANK slots and the coin switch, and
// 16x16 sprites over the picture: sent, shown and healed.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arcade/arcdac.h"
#include "arcade/arclist.h"
#include "arcade/arcroms.h"
#include "arcade/arcrun.h"
#include "arcade/arcscreen.h"

// cvsd.h's cvsd_need(), which arc_roms_need() calls: on the cart it's the
// SDK's cvneed.c, reading the menu's block in the cart's RAM. Here there's
// no block, as from a menu before firmware 1.11.
const char *cvsd_need(int k, fs_file_t *f) {
    (void)k;
    (void)f;
    return NULL;
}

static int fails;
#define CHECK(c, ...)                                   \
    do {                                                \
        if (!(c)) {                                     \
            printf("lib/arcade: FAIL line %d: ", __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
            fails++;                                    \
        }                                               \
    } while (0)

static uint32_t rng = 12345;
static uint32_t rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

// ---- the console, as test/host/host.c models it ---------------------------------------
static uint8_t vram[0x4000], vdp_regs[8];
typedef struct {
    uint32_t kit;                       // by the header's costs, from the first command
    uint32_t real;                      // by MAME's (a sound byte 51)
    uint32_t vb;                        // the blank part, by the header's
    uint32_t vb_vram;                   // video RAM bytes in the blank part
    uint32_t psg;                       // sound bytes
    uint32_t at[ARC_PCM_N + 8];         // each sound command's start, by the header's
    int nat;
} cost_t;
// a list's bytes into vram, and its costs; false if it's malformed
static bool run_list(const uint8_t *s, size_t n, cost_t *c) {
    size_t i = 0;
    bool vblank = true;
    memset(c, 0, sizeof *c);
    for (;;) {
        if (i >= n) return false;
        const uint8_t op = s[i];
        if (op == 1) {
            if (i + 4 > n || !s[i + 3] || i + 4 + s[i + 3] > n || !(s[i + 2] & 0x40)) return false;
            const uint16_t a = (uint16_t)((s[i + 1] | s[i + 2] << 8) & 0x3FFF);
            for (int k = 0; k < s[i + 3]; k++) vram[(a + k) & 0x3FFF] = s[i + 4 + k];
            const uint32_t t = 106 + (vblank ? 23u : 31u) * s[i + 3];
            c->kit += t;
            c->real += t;
            if (vblank) c->vb_vram += s[i + 3];
            i += 4u + s[i + 3];
        } else if (op == 2) {
            if (i + 2 + s[i + 1] > n || !s[i + 1]) return false;
            if (c->nat < (int)(sizeof c->at / sizeof c->at[0])) c->at[c->nat++] = c->kit;
            c->kit += 75 + 52u * s[i + 1];
            c->real += 75 + 51u * s[i + 1];
            c->psg += s[i + 1];
            i += 2u + s[i + 1];
        } else if (op == 3 && vblank) {
            if (s[i + 2] & 0x80) vdp_regs[s[i + 2] & 7] = s[i + 1];
            c->kit += 114;
            c->real += 114;
            i += 3;
        } else if (op == 0) {
            if (vblank) {
                vblank = false;
                c->kit += 54;
                c->real += 54;
                c->vb = c->kit;
                i++;
            } else {
                c->kit += 52;
                c->real += 52;
                return i + 1 == n;
            }
        } else {
            return false;
        }
    }
}

// ---- lists -----------------------------------------------------------------------------
static uint8_t list[16384];

static void fill_quiet(void *ctx, arc_list_t *l, uint32_t until) {
    (void)ctx;
    static const uint8_t zeros[255] = {0};
    while (l->t + ARC_RUN_T + ARC_BYTE_T <= until) {
        int n = (int)(until - l->t - ARC_RUN_T) / ARC_BYTE_T;
        if (n > 255) n = 255;
        arc_list_run_bytes(l, 0x3800, zeros, n);
    }
}

static void test_lists(void) {
    arc_list_t l;
    arc_list_plain(&l, list);
    static const uint8_t d[4] = {1, 2, 3, 4}, p[2] = {0x9F, 0xBF};
    arc_list_reg(&l, 7, 0x41);
    arc_list_run_bytes(&l, 0x2000, d, 4);
    arc_list_psg(&l, p, 2);
    arc_list_end_blank(&l);
    arc_list_run_bytes(&l, 0x0010, d, 4);
    const size_t n = arc_list_end(&l);
    cost_t c;
    CHECK(run_list(list, n, &c), "a plain list isn't one");
    CHECK(c.kit + ARC_START_T == l.t, "a plain list's cost %u, the kernel's %u", (unsigned)l.t, (unsigned)(c.kit + ARC_START_T));
    CHECK(vram[0x2003] == 4 && vram[0x0010] == 1, "a run's bytes");
    CHECK(l.psg == 2 && c.psg == 2, "its sound bytes");
    arc_list_plain(&l, list);
    CHECK(arc_list_room(&l) == 255, "a list's room at the start");

    // a back-to-back list with nothing but samples and runs: by the
    // header's costs ARC_PCM_LIST_T, give or take a run's rounding; by
    // MAME's, over a frame; the samples where arc_pcm_at says
    arc_pcm_t pcm = {.ns = 3, .nmore = 8, .more = {0x81, 0x00, 0xA1, 0x00, 0xC1, 0x00, 0xE4, 0xFF}};
    for (int k = 0; k < ARC_PCM_N; k++) pcm.s[k][0] = 0x9F, pcm.s[k][1] = 0xBF, pcm.s[k][2] = 0xDF;
    const size_t m = arc_pcm_list(list, &pcm, fill_quiet, NULL);
    CHECK(run_list(list, m, &c), "a back-to-back list isn't one");
    CHECK(c.vb == ARC_END_VB_T && !c.vb_vram, "a back-to-back list's blank part isn't empty");
    CHECK(c.kit + 40 >= ARC_PCM_LIST_T && c.kit <= ARC_PCM_LIST_T + 160, "a back-to-back list's %u cycles", (unsigned)c.kit);
    CHECK(c.real + ARC_KERNEL_T > ARC_FRAME_T, "MAME: %u", (unsigned)(c.real + ARC_KERNEL_T));
    CHECK(c.nat == ARC_PCM_N, "%d sound commands", c.nat);
    int worst = 0;
    for (int k = 1; k < ARC_PCM_N; k++) {
        const int off = (int)arc_pcm_at(k) - (int)c.at[k];
        if (off < 0 || off > worst) worst = off < 0 ? 999 : off;
    }
    CHECK(worst < ARC_BYTE_T, "a sample %d cycles off its time", worst);
    printf("lib/arcade: a back-to-back list: %u cycles by the header, %u + %u in MAME, %u sound bytes, samples up to %d early\n",
           (unsigned)c.kit, (unsigned)c.real, (unsigned)ARC_KERNEL_T, (unsigned)c.psg, worst);
}

// ---- the picture -----------------------------------------------------------------------
static arc_screen_t scr;
static uint8_t px[ARC_W * ARC_H], shown[ARC_W * ARC_H], cpx[ARC_W * ARC_H];

// the console's picture from the model's video RAM (names i in each third)
static void console_picture(uint8_t *out) {
    for (int y = 0; y < ARC_H; y++)
        for (int x = 0; x < ARC_W; x++) {
            const unsigned name = vram[ARC_NAMES + (y >> 3) * 32 + (x >> 3)] + (unsigned)(y >> 6) * 256;
            const unsigned a = name * 8 + (y & 7);
            const uint8_t col = vram[ARC_COLOURS + a];
            uint8_t c = vram[ARC_PATTERNS + a] & (0x80 >> (x & 7)) ? col >> 4 : col & 15;
            out[y * ARC_W + x] = c ? c : ARC_BLACK;
        }
}

// a picture with two colours in every 8 pixels (so the console can show it exactly)
static void two_colour_picture(int seed) {
    for (int y = 0; y < ARC_H; y++)
        for (int cx = 0; cx < 32; cx++) {
            const uint8_t a = (uint8_t)(1 + (cx + y / 8 + seed) % 15), b = (uint8_t)(1 + (cx * 3 + y + seed * 5) % 15);
            for (int i = 0; i < 8; i++) px[y * ARC_W + cx * 8 + i] = ((i + y + seed) & 3) ? a : b;
        }
}

static int lists_until_settled(bool pcm, const arc_pcm_t *p, int most) {
    int n = 0;
    cost_t c;
    while (n < most) {
        const size_t len = pcm ? arc_screen_pcm_list(&scr, list, p) : arc_screen_plain_list(&scr, list, NULL, 0);
        n++;
        if (!run_list(list, len, &c)) {
            CHECK(0, "a malformed list");
            return n;
        }
        if (pcm) {
            CHECK(c.vb == ARC_END_VB_T && !c.vb_vram, "a back-to-back list writes its blank part");
            CHECK(c.real + ARC_KERNEL_T > ARC_FRAME_T, "a back-to-back list short in MAME: %u", (unsigned)(c.real + ARC_KERNEL_T));
            CHECK(c.psg <= ARC_PCM_BYTES_MAX, "%u sound bytes", (unsigned)c.psg);
        } else {
            CHECK(c.kit + ARC_START_T <= ARC_LIST_LIMIT, "a plain list of %u", (unsigned)(c.kit + ARC_START_T));
            CHECK(c.vb + ARC_START_T <= ARC_VB_LIMIT, "a plain list's blank part of %u", (unsigned)(c.vb + ARC_START_T));
        }
        if (!scr.dirty) break;
    }
    return n;
}

static void test_screen(arc_dac_t *dac) {
    memset(vram, 0x5A, sizeof vram);    // (whatever the console had)
    arc_screen_init(&scr);
    two_colour_picture(0);
    arc_screen_canvas(&scr, px);
    const int plain = lists_until_settled(false, NULL, 200);
    console_picture(cpx);
    arc_screen_shown(&scr, shown);
    CHECK(!memcmp(shown, px, sizeof px), "plain lists: the model's picture isn't the one drawn");
    CHECK(!memcmp(cpx, px, sizeof px), "plain lists: the console's picture isn't the one drawn");

    // the next picture, through lists with samples in them
    int16_t s[ARC_PCM_N];
    for (int k = 0; k < ARC_PCM_N; k++) s[k] = (int16_t)(8000 * sinf((float)k * 0.3f));
    two_colour_picture(7);
    arc_screen_canvas(&scr, px);
    const int pcm = lists_until_settled(true, arc_dac_samples(dac, s, ARC_PCM_N), 200);
    console_picture(cpx);
    CHECK(!memcmp(cpx, px, sizeof px), "back-to-back lists: the console's picture isn't the one drawn");
    // a still picture costs nothing: redrawn the same, nothing to send
    arc_screen_canvas(&scr, px);
    CHECK(arc_screen_backlog(&scr) == 0, "the same picture again: %u bytes to send", (unsigned)arc_screen_backlog(&scr));

    // back to plain lists: the first two keep out of the blank part, the first is short
    cost_t c;
    uint8_t psg[10];
    const int np = arc_dac_silence(dac, psg);
    two_colour_picture(3);
    arc_screen_canvas(&scr, px);
    size_t len = arc_screen_plain_list(&scr, list, psg, np);
    CHECK(run_list(list, len, &c) && c.vb == ARC_END_VB_T && c.kit < 1000, "the first plain list after samples: %u cycles", (unsigned)c.kit);
    len = arc_screen_plain_list(&scr, list, psg, np);
    CHECK(run_list(list, len, &c) && c.vb == ARC_END_VB_T && !c.vb_vram, "the second plain list after samples writes its blank part");
    lists_until_settled(false, NULL, 200);
    console_picture(cpx);
    CHECK(!memcmp(cpx, px, sizeof px), "back to plain lists: the console's picture isn't the one drawn");

    // a picture with any colours: every 8 pixels come out as two of theirs
    for (size_t i = 0; i < sizeof px; i++) px[i] = (uint8_t)(1 + rnd() % 15);
    arc_screen_canvas(&scr, px);
    lists_until_settled(false, NULL, 400);
    console_picture(cpx);
    arc_screen_wanted(&scr, shown);
    CHECK(!memcmp(cpx, shown, sizeof px), "any colours: the console's picture isn't the one wanted");
    printf("lib/arcade: a picture in %d plain lists, the next in %d with samples\n", plain, pcm);

    // runs given as the console's two bytes (arc_screen_span_bytes)
    {
        const unsigned a = 5 * 256 + 12 * 8 + 3;
        const uint8_t vp = scr.vram_pat[a], vc = scr.vram_col[a];
        // the same pixels the other way round: the console's bytes stay
        arc_screen_span_bytes(&scr, a, (uint8_t)~vp, (uint8_t)(vc << 4 | vc >> 4));
        arc_screen_band(&scr, a / 256);
        CHECK(arc_screen_backlog(&scr) == 0 && scr.want_pat[a] == vp && scr.want_col[a] == vc,
              "span bytes: the same pixels the other way round send %u bytes", (unsigned)arc_screen_backlog(&scr));
        // other pixels: sent, and the console shows them
        for (unsigned k = 0; k < 64; k++)
            arc_screen_span_bytes(&scr, 2 * 256 + k * 3, (uint8_t)rnd(), (uint8_t)((1 + rnd() % 15) << 4 | (1 + rnd() % 15)));
        arc_screen_band(&scr, 2);
        CHECK(arc_screen_backlog(&scr) > 0, "span bytes: new runs send nothing");
        lists_until_settled(false, NULL, 200);
        console_picture(cpx);
        arc_screen_wanted(&scr, shown);
        CHECK(!memcmp(cpx, shown, sizeof px), "span bytes: the console's picture isn't the one wanted");
        // a run still to go that comes back to the console's copy goes anyway
        const uint8_t p2 = scr.vram_pat[a], c2 = scr.vram_col[a];
        arc_screen_span_bytes(&scr, a, (uint8_t)~p2, c2 == 0x11 ? 0x22 : 0x11);
        arc_screen_span_bytes(&scr, a, p2, c2);
        arc_screen_band(&scr, a / 256);
        CHECK(arc_screen_backlog(&scr) > 0, "span bytes: a run changed and changed back isn't sent again");
        lists_until_settled(false, NULL, 200);
        CHECK(arc_screen_backlog(&scr) == 0 && scr.vram_pat[a] == p2, "span bytes: the run changed back didn't settle");
    }

    // the console's tables unknown (the screen's copy lent as scratch): all of it goes again
    memset(vram, 0x5A, sizeof vram);
    arc_screen_unknown(&scr);
    CHECK(arc_screen_backlog(&scr) == 2 * ARC_BYTES, "unknown: %u bytes to send, not all", (unsigned)arc_screen_backlog(&scr));
    lists_until_settled(false, NULL, 400);
    console_picture(cpx);
    arc_screen_wanted(&scr, shown);
    CHECK(!memcmp(cpx, shown, sizeof px), "unknown: the console's picture isn't the one wanted");

    CHECK(arc_nearest(0xFFFFFF, 0) == 15 && arc_nearest(0x000000, 0) == 1 && arc_nearest(0x808080, 0) == 14,
          "the nearest colours of white, black and grey");
    CHECK(arc_nearest(0xFFFFFF, 15) != 15, "the nearest but one");
    CHECK(arc_nearer(15, 15, 1) && !arc_nearer(15, 1, 15), "nearer");
}

// ---- the DAC ---------------------------------------------------------------------------
static void test_dac(arc_dac_t *d) {
    arc_dac_init(d);
    int16_t s[ARC_PCM_N];
    for (int rep = 0; rep < 4; rep++) {
        for (int k = 0; k < ARC_PCM_N; k++) s[k] = (int16_t)(12000 * sinf((float)(rep * ARC_PCM_N + k) * 0.05f));
        const arc_pcm_t *p = arc_dac_samples(d, s, ARC_PCM_N);
        CHECK(p->ns == 3 && p->nmore == 8, "a list's bytes");
        for (int k = 0; k < ARC_PCM_N; k++) {
            int seen = 0;
            int a[3] = {0, 0, 0};
            for (int j = 0; j < 3; j++) {
                const uint8_t b = p->s[k][j];
                const int ch = (b >> 5) & 3;
                CHECK((b & 0x90) == 0x90 && ch < 3, "sample %d's byte %02X isn't a tone's volume", k, b);
                seen |= 1 << ch;
                a[ch < 3 ? ch : 0] = b & 15;
            }
            CHECK(seen == 7, "sample %d doesn't write all three", k);
            if (rep == 3) {                         // (the DAC up to its level by then)
                const double got = arc_dac_level(d, a[0], a[1], a[2]), want = arc_dac_want(d, s[k]);
                CHECK(fabs(got - want) < 1e-6, "sample %d: the table's triple not written", k);
            }
        }
    }
    // the level follows the sample: louder up, the middle at ARC_DAC_MID
    const float step = d->top / (float)(d->levels - 1);
    CHECK(fabsf(arc_dac_want(d, 0) - ARC_DAC_MID * step) < 0.03f, "the middle: %f", (double)arc_dac_want(d, 0));
    CHECK(arc_dac_want(d, 32767) > arc_dac_want(d, 16000) && arc_dac_want(d, 16000) > arc_dac_want(d, 0), "louder is higher");
    CHECK(arc_dac_want(d, 32767) <= d->top + 0.03f && arc_dac_want(d, -32768) >= -0.001f, "the ends");
    uint8_t psg[10];
    CHECK(arc_dac_silence(d, psg) == 10 && psg[9] == 0xFF && !d->on, "silence");
    CHECK(arc_dac_samples(d, s, 0)->s[0][0] != 0, "samples of none: the middle");
}

// ---- the ROMs --------------------------------------------------------------------------
static uint8_t file[4096];
static uint32_t file_n;
static bool mem_read(void *ctx, uint32_t pos, uint8_t *dst, uint32_t n) {
    (void)ctx;
    if (pos > file_n || n > file_n - pos) return false;
    memcpy(dst, file + pos, n);
    return true;
}
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v), put16(p + 2, v >> 16); }

// a zip of entries (name, method, data packed, size, CRC-32)
typedef struct { const char *name; uint16_t method; const uint8_t *data; uint32_t packed, size, crc; } entry_t;
static void make_zip(const entry_t *e, int n) {
    uint32_t at = 0, local[8];
    for (int i = 0; i < n; i++) {
        local[i] = at;
        uint8_t *h = file + at;
        memset(h, 0, 30);
        put32(h, 0x04034B50);
        put16(h + 8, e[i].method);
        put32(h + 14, e[i].crc);
        put32(h + 18, e[i].packed);
        put32(h + 22, e[i].size);
        put16(h + 26, (uint32_t)strlen(e[i].name));
        memcpy(h + 30, e[i].name, strlen(e[i].name));
        at += 30 + (uint32_t)strlen(e[i].name);
        memcpy(file + at, e[i].data, e[i].packed);
        at += e[i].packed;
    }
    const uint32_t cd = at;
    for (int i = 0; i < n; i++) {
        uint8_t *h = file + at;
        memset(h, 0, 46);
        put32(h, 0x02014B50);
        put16(h + 10, e[i].method);
        put32(h + 16, e[i].crc);
        put32(h + 20, e[i].packed);
        put32(h + 24, e[i].size);
        put16(h + 28, (uint32_t)strlen(e[i].name));
        put32(h + 42, local[i]);
        memcpy(h + 46, e[i].name, strlen(e[i].name));
        at += 46 + (uint32_t)strlen(e[i].name);
    }
    uint8_t *end = file + at;
    memset(end, 0, 22);
    put32(end, 0x06054B50);
    put16(end + 8, (uint32_t)n);
    put16(end + 10, (uint32_t)n);
    put32(end + 12, at - cd);
    put32(end + 16, cd);
    file_n = at + 22;
}

// 256 bytes, deflated by zlib (raw, level 9)
static const uint8_t packed[253] = {
    0x63, 0x60, 0xe7, 0x13, 0x95, 0x51, 0xd6, 0x32, 0xb4, 0xb4, 0x73, 0xf7, 0x09, 0x8d, 0x4a, 0xce, 0x28, 0x2a, 0xad, 0x69,
    0xef, 0x9b, 0x38, 0x63, 0xf1, 0xea, 0x35, 0x5b, 0xf7, 0x1d, 0x3f, 0x71, 0xf1, 0xd6, 0x93, 0xc7, 0xaf, 0x3e, 0xfe, 0x00,
    0xaa, 0x91, 0x95, 0x52, 0xd6, 0x30, 0x04, 0xaa, 0x09, 0x0b, 0x8c, 0x48, 0xce, 0x02, 0xaa, 0xe9, 0xef, 0x98, 0x38, 0x6b,
    0x31, 0x50, 0xcd, 0x89, 0xf3, 0xc7, 0xee, 0x5e, 0x79, 0xfd, 0xe8, 0xe7, 0xc7, 0x6f, 0xfc, 0x2c, 0xb2, 0x42, 0xda, 0x0a,
    0x56, 0xb6, 0x26, 0xfe, 0x6e, 0x91, 0x01, 0xd9, 0xc9, 0x29, 0xb5, 0x65, 0xfd, 0x0d, 0x33, 0x27, 0xad, 0x59, 0xbd, 0x68,
    0xe7, 0x06, 0xa0, 0x9a, 0xab, 0x97, 0x5e, 0x3f, 0xf8, 0x09, 0x54, 0x23, 0x27, 0x29, 0xa0, 0xad, 0x04, 0x54, 0xe3, 0xee,
    0x10, 0x19, 0x94, 0x0d, 0x54, 0x33, 0x61, 0xfa, 0xbc, 0xd6, 0x9e, 0xcd, 0xbb, 0x16, 0xae, 0x5c, 0x77, 0xfd, 0xce, 0xd1,
    0x53, 0x9f, 0x7f, 0x3c, 0x7a, 0xfa, 0x46, 0x5c, 0x8e, 0x91, 0xc3, 0xd8, 0xda, 0x46, 0x55, 0x2f, 0x3c, 0xc2, 0xd1, 0xab,
    0xa4, 0xb8, 0x2a, 0x31, 0x03, 0xa8, 0xa6, 0xb7, 0x6b, 0xf3, 0x8e, 0x85, 0x40, 0x35, 0xc7, 0x0e, 0x9e, 0xf8, 0xfc, 0x0b,
    0xa8, 0x46, 0x5e, 0x82, 0x91, 0xcb, 0x18, 0xa8, 0x26, 0x22, 0x3e, 0xcc, 0xd7, 0xa5, 0xba, 0x28, 0x33, 0x31, 0x6d, 0xfe,
    0x94, 0xde, 0xa6, 0xdd, 0x1b, 0x56, 0xad, 0x5d, 0x72, 0xff, 0xda, 0xc9, 0x03, 0xbf, 0x3f, 0x7f, 0x79, 0xfb, 0x4c, 0x5e,
    0x80, 0x93, 0xc9, 0xc6, 0xda, 0x48, 0x53, 0x01, 0xa8, 0xc6, 0xd5, 0xa9, 0xba, 0x20, 0x13, 0xa8, 0xa6, 0xaf, 0xb3, 0x61,
    0xf7, 0x26, 0xa0, 0x9a, 0xeb, 0x17, 0x4e, 0x1e, 0xfa, 0x0d, 0x54, 0x03, 0x00};

static void test_roms(void) {
    static uint8_t deflated_rom[256], stored_rom[64], loose_rom[16], to[3][256], buf[2048];
    for (int i = 0; i < 256; i++) deflated_rom[i] = (uint8_t)(((i * 7) ^ (i >> 3)) & 255);
    for (int i = 0; i < 64; i++) stored_rom[i] = (uint8_t)(i * 13 + 1);
    for (int i = 0; i < 16; i++) loose_rom[i] = (uint8_t)(0xA0 + i);
    CHECK(arc_crc32(0, "123456789", 9) == 0xCBF43926u, "CRC-32's check value");
    CHECK(arc_crc32(0, deflated_rom, 256) == 0x671af4ebu, "the deflated ROM's CRC-32");
    const arc_rom_t roms[3] = {
        {"a.1", 256, 0x671af4ebu, to[0]},
        {"b.2", 64, arc_crc32(0, stored_rom, 64), to[1]},
        {"c.3", 16, arc_crc32(0, loose_rom, 16), to[2]},
    };
    // a zip with one deflated and one stored (the names don't matter), and a wrong one
    static uint8_t wrong[64];
    memcpy(wrong, stored_rom, 64);
    wrong[5] ^= 1;
    const entry_t e[3] = {
        {"wrong.bin", 0, wrong, 64, 64, arc_crc32(0, wrong, 64)},
        {"x", 8, packed, sizeof packed, 256, 0x671af4ebu},
        {"y", 0, stored_rom, 64, 64, arc_crc32(0, stored_rom, 64)},
    };
    make_zip(e, 3);
    uint32_t found = arc_roms_take(mem_read, NULL, file_n, roms, 3, 0, buf, sizeof buf);
    CHECK(found == 3, "from the zip: found %X", (unsigned)found);
    CHECK(!memcmp(to[0], deflated_rom, 256) && !memcmp(to[1], stored_rom, 64), "the zip's ROMs in their places");
    const char *first;
    CHECK(arc_roms_missing(roms, 3, found, &first) == 1 && !strcmp(first, "c.3"), "one missing, c.3");
    // a loose file: known by its size and CRC-32
    memcpy(file, loose_rom, 16);
    file_n = 16;
    found = arc_roms_take(mem_read, NULL, file_n, roms, 3, found, buf, sizeof buf);
    CHECK(found == 7 && !memcmp(to[2], loose_rom, 16), "the loose ROM");
    // a file of a ROM's size with the wrong bytes, and a ROM already found: not taken
    memset(to[2], 0, 16);
    file[0] ^= 0xFF;
    CHECK(arc_roms_take(mem_read, NULL, 16, roms, 3, 3, buf, sizeof buf) == 3, "a wrong ROM taken");
    file[0] ^= 0xFF;
    CHECK(arc_roms_take(mem_read, NULL, 16, roms, 3, 7, buf, sizeof buf) == 7 && to[2][0] == 0, "a ROM taken twice");
    // a zip too big for buf: nothing taken, nothing broken
    make_zip(e, 3);
    CHECK(arc_roms_take(mem_read, NULL, file_n, roms, 3, 0, buf, 200) == 0, "a zip bigger than its room");
    CHECK(arc_roms_missing(roms, 3, 0, &first) == 3 && !strcmp(first, "a.1"), "all missing");

    // a zip in memory with other bytes after it, as armcount's --load leaves
    // one: its size, then its ROMs, into a scratch buffer in two groups with
    // the zip's pieces after each group's
    make_zip(e, 3);
    static uint8_t loaded[8192], scratch[1024];
    memset(loaded, 0, sizeof loaded);
    memcpy(loaded, file, file_n);
    static const uint8_t fake[22] = {'P', 'K', 5, 6};     // an end record that isn't one
    memcpy(loaded + 5000, fake, sizeof fake);
    CHECK(arc_zip_size(loaded, sizeof loaded) == file_n, "the zip's size: %u", (unsigned)arc_zip_size(loaded, sizeof loaded));
    CHECK(arc_zip_size(loaded + 1, sizeof loaded - 1) == 0 && arc_zip_size(loaded, 21) == 0, "no zip");
    arc_rom_t group0[2] = {roms[1], roms[0]}, group1[1] = {roms[0]};
    size_t used = arc_roms_place(group0, 2, scratch);
    CHECK(used == 320 && group0[0].to == scratch && group0[1].to == scratch + 64, "placed one after another");
    const uint32_t size = arc_zip_size(loaded, sizeof loaded);
    found = arc_roms_take_mem(loaded, size, group0, 2, 0, scratch + used, (uint32_t)(sizeof scratch - used));
    CHECK(found == 3 && !memcmp(scratch, stored_rom, 64) && !memcmp(scratch + 64, deflated_rom, 256),
          "group 0 from memory, in the scratch");
    memset(scratch, 0, sizeof scratch);
    used = arc_roms_place(group1, 1, scratch);
    found = arc_roms_take_mem(loaded, size, group1, 1, 0, scratch + used, (uint32_t)(sizeof scratch - used));
    CHECK(found == 1 && used == 256 && !memcmp(scratch, deflated_rom, 256), "group 1 over it");
    CHECK(arc_roms_take_mem(loaded, size, group1, 1, 0, scratch + used, 100) == 0, "too little room after the group");
}

// ---- the run loop and the coin ---------------------------------------------------------
static void test_run(void) {
    // a board of 3 MHz with a VBLANK every 50,000 cycles (60 Hz): a list is
    // 16.86 ms, so nearly every list has one, and once in a while two
    arc_run_t r;
    const uint64_t q16 = ARC_CYCLES_Q16(3000000);
    arc_run_start(&r, 0, q16, 2600, 4);
    uint64_t t = 0, next_vb = 50000;
    int made = 0, none = 0;
    for (int list_n = 0; list_n < 600; list_n++) {
        const uint64_t to = arc_run_next(&r);
        while (next_vb <= to) {
            t = next_vb;
            const int k = arc_run_vblank(&r, t);
            CHECK(k == 0 || k == 1, "a slot");
            next_vb += 50000;
        }
        t = to;
        const int k = arc_run_picture(&r, false);
        if (k >= 0) made++;
        else none++;
    }
    const double per_list = (double)q16 / 65536.0;
    CHECK(fabs(per_list - 3000000.0 * ARC_PCM_PERIOD_T / ARC_CONSOLE_HZ) < 1, "a list's cycles");
    CHECK(made > 580 && made <= 600, "%d pictures in 600 lists (%d without)", made, none);
    // busy: a picture at most every `skip` lists
    arc_run_start(&r, 0, q16, 2600, 4);
    next_vb = 50000;
    made = 0;
    for (int list_n = 0; list_n < 40; list_n++) {
        const uint64_t to = arc_run_next(&r);
        while (next_vb <= to) arc_run_vblank(&r, next_vb), next_vb += 50000;
        if (arc_run_picture(&r, true) >= 0) made++;
    }
    CHECK(made >= 8 && made <= 11, "busy: %d pictures in 40 lists", made);

    // lists run again: frames counted against lists published (test/run.sh's
    // arcade-late checks it against the console's model)
    arc_late_t late;
    arc_late_start(&late, 1000, false);
    for (int i = 0; i < 50; i++) arc_late_published(&late);
    CHECK(arc_late(&late, 1049, true) == 0, "in step, the last waiting");
    CHECK(arc_late(&late, 1050, false) == 0 && arc_late(&late, 1047, true) == 0, "in step");
    CHECK(arc_late(&late, 1052, true) == 3, "3 run again: %u", (unsigned)arc_late(&late, 1052, true));
    arc_late_start(&late, 0xFFFFFFF0u, true);           // one waiting at the start, and the count wrapping
    for (int i = 0; i < 40; i++) arc_late_published(&late);
    CHECK(arc_late(&late, 0xFFFFFFF0u + 40, true) == 0 && arc_late(&late, 0xFFFFFFF0u + 42, true) == 2, "across the wrap");

    // the coin: two quick presses are two coins, 6 lists each with 3 between
    arc_coin_t c = {0};
    char seen[40] = "";
    const bool key[] = {1, 0, 1, 1, 0};
    for (int i = 0; i < 24; i++) seen[i] = arc_coin(&c, i < 5 && key[i]) ? '#' : '.';
    CHECK(!strcmp(seen, "######...######........."), "the coin: %s", seen);
}

// ---- runs left black, a picture healed, a picture in parts ------------------------------
static void test_black(void) {
    static arc_black_t bw;
    memset(&bw, 0, sizeof bw);
    CHECK(!arc_black_skip(&bw, 100, true), "a run's first black is drawn");
    CHECK(arc_black_skip(&bw, 100, true), "black again: left as it is");
    CHECK(!arc_black_skip(&bw, 100, false) && !arc_black_skip(&bw, 100, true), "not black, then black: both drawn");
    arc_black_forget(&bw, 100);
    CHECK(!arc_black_skip(&bw, 100, true), "forgotten: drawn");
    arc_black_all(&bw);
    CHECK(arc_black_skip(&bw, ARC_BYTES - 1, true) && arc_black_skip(&bw, 0, true), "all black");
}

static void test_heal(arc_dac_t *dac) {
    static const uint8_t kernel[8] = {0x02, 0xE0, 0x06, 0xFF, 0x03, 0x36, 0x07, 0x01};
    int16_t smp[ARC_PCM_N];
    for (int k = 0; k < ARC_PCM_N; k++) smp[k] = (int16_t)(6000 * sinf((float)k * 0.21f));
    memset(vram, 0x5A, sizeof vram);
    memcpy(vdp_regs, kernel, 8);
    arc_screen_init(&scr);
    two_colour_picture(11);
    arc_screen_canvas(&scr, px);
    const arc_pcm_t *p = arc_dac_samples(dac, smp, ARC_PCM_N);
    lists_until_settled(true, p, 400);
    // what a byte read wrong can do: a green border, the patterns' table
    // moved, sprites on, wrong names and table bytes
    vdp_regs[7] = 0x02;
    vdp_regs[4] = 0x00;
    vram[0x1B00] = 0x40;
    vram[0x1850] = 0x00;
    vram[0x1A80] = 0x33;
    vram[ARC_PATTERNS + 0x900] ^= 0xFF;
    vram[ARC_COLOURS + 0xC40] = 0xF2;
    arc_heal_t h;
    arc_heal_init(&h);
    int regs_at = -1, names_at = -1, tables_at = -1, worst_late = 0;
    cost_t c;
    for (int n = 1; n <= 400 && (tables_at < 0 || names_at < 0 || regs_at < 0); n++) {
        // a busy picture in the first 60 lists, then still
        if (n <= 60) {
            two_colour_picture(11 + n);
            arc_screen_canvas(&scr, px);
        }
        arc_heal_tables(&h, &scr, 32);
        const size_t m = arc_screen_pcm_list(&scr, list, p);
        const size_t len = arc_heal_list(&h, &scr, list, m);
        if (!run_list(list, len, &c)) {
            CHECK(0, "a healed list is malformed");
            return;
        }
        CHECK(len <= m && len + 1 >= m, "a healed list's length %u from %u", (unsigned)len, (unsigned)m);
        CHECK(c.real + ARC_KERNEL_T > ARC_FRAME_T && c.kit <= ARC_PCM_LIST_T + 160, "a healed list: %u cycles", (unsigned)c.kit);
        CHECK(c.vb_vram == 0, "a healed list writes video RAM in its blank part");
        for (int k = 0; k < ARC_PCM_N && k < c.nat; k++) {
            const int late = (int)c.at[k] - (int)arc_pcm_at(k);
            if (late > worst_late) worst_late = late;
        }
        if (regs_at < 0 && !memcmp(vdp_regs, kernel, 8)) regs_at = n;
        if (names_at < 0) {
            bool ok = vram[0x1B00] == 0xD0;
            for (int i = 0; i < 768 && ok; i++) ok = vram[ARC_NAMES + i] == (uint8_t)i;
            if (ok) names_at = n;
        }
        if (n > 60 && tables_at < 0) {
            console_picture(cpx);
            arc_screen_wanted(&scr, shown);
            if (!memcmp(cpx, shown, sizeof cpx)) tables_at = n;
        }
    }
    CHECK(regs_at > 0 && regs_at <= 8, "the registers right after %d lists", regs_at);
    CHECK(names_at > 0 && names_at <= 150, "the names and $1B00 right after %d lists", names_at);
    CHECK(tables_at > 0, "the tables never right");
    CHECK(worst_late <= ARC_REG_T, "a sample %d cycles late", worst_late);
    CHECK(h.healed > 0 && arc_heal_busy(&h, &scr) == false, "healed %u lists", (unsigned)h.healed);
    printf("lib/arcade: healed: the registers in %d lists, the names and $1B00 in %d, the tables in %d; samples up to %d late\n",
           regs_at, names_at, tables_at, worst_late);
}

// ---- sprites ----------------------------------------------------------------------------
// the model's sprites over its picture, as the TMS9918 shows 16x16 ones
// (R1 $E2): the attributes at $1B00 to the first $D0, the patterns at
// $3800, the first 4 on a line, a lower number in front
static void console_sprites(uint8_t *out) {
    for (int y = 0; y < ARC_H; y++) {
        int on = 0;
        bool done[ARC_W] = {false};
        for (int k = 0; k < 32; k++) {
            const uint8_t *a = vram + 0x1B00 + 4 * k;
            if (a[0] == 0xD0) break;
            const int top = (a[0] > 0xE0 ? a[0] - 256 : a[0]) + 1;
            if (y < top || y >= top + 16) continue;
            if (++on > 4) break;
            const uint8_t *pat = vram + 0x3800 + 32 * (a[2] >> 2 & 63);
            const int r = y - top, x0 = a[1] - (a[3] & 0x80 ? 32 : 0);
            for (int i = 0; i < 16; i++) {
                const int x = x0 + i;
                const bool on_px = (i < 8 ? pat[r] >> (7 - i) : pat[16 + r] >> (15 - i)) & 1;
                if (x < 0 || x >= ARC_W || !on_px || done[x] || !(a[3] & 15)) continue;
                done[x] = true;
                out[y * ARC_W + x] = a[3] & 15;
            }
        }
    }
}

static void test_sprites(arc_dac_t *dac) {
    static const uint8_t kernel[8] = {0x02, 0xE0, 0x06, 0xFF, 0x03, 0x36, 0x07, 0x01};
    static arc_sprites_t spr;
    memset(vram, 0x5A, sizeof vram);
    vram[0x1B00] = 0xD0;                // (the kernel's: no sprites)
    memcpy(vdp_regs, kernel, 8);
    arc_screen_init(&scr);
    arc_screen_sprites(&scr, &spr);
    two_colour_picture(5);
    arc_screen_canvas(&scr, px);
    lists_until_settled(false, NULL, 200);
    CHECK(vdp_regs[1] == 0xE2, "16x16 sprites: R1 $%02x", vdp_regs[1]);
    // 20 patterns; 14 sprites a picture, moving, 6 of them on lines 40-55
    // (only 4 show there), through lists with samples and plain ones
    static uint16_t pool[20][16];
    for (int p = 0; p < 20; p++)
        for (int r = 0; r < 16; r++) pool[p][r] = (uint16_t)rnd();
    int16_t smp[ARC_PCM_N];
    for (int k = 0; k < ARC_PCM_N; k++) smp[k] = (int16_t)(5000 * sinf((float)k * 0.17f));
    const arc_pcm_t *p = arc_dac_samples(dac, smp, ARC_PCM_N);
    arc_sprite_t sl[14];
    int wrong = 0, behind = 0;
    cost_t c;
    for (int n = 0; n < 120; n++) {
        if (n < 90) {
            for (int i = 0; i < 14; i++) {
                arc_sprite_t *a = &sl[i];
                a->x = (int16_t)((i * 37 + n * (i + 1)) % 288 - 32);
                a->y = (int16_t)(i < 6 ? 40 + i % 3 : (i * 23 + n * 3) % 200 - 8);
                a->colour = (uint8_t)(2 + (i + n / 10) % 14);
                memcpy(a->rows, pool[(i + n / 3) % 20], sizeof a->rows);
            }
            arc_sprites_set(&scr, sl, 14);
        }
        const bool pcm = n % 5 != 4;
        const size_t len = pcm ? arc_screen_pcm_list(&scr, list, p) : arc_screen_plain_list(&scr, list, NULL, 0);
        if (!run_list(list, len, &c)) {
            CHECK(0, "a list with sprites is malformed");
            return;
        }
        if (pcm) CHECK(c.vb == ARC_END_VB_T && !c.vb_vram, "a back-to-back list with sprites writes its blank part");
        else CHECK(c.kit + ARC_START_T <= ARC_LIST_LIMIT, "a plain list with sprites: %u", (unsigned)(c.kit + ARC_START_T));
        // what the console shows is what the screen thinks it shows
        console_picture(cpx);
        console_sprites(cpx);
        arc_screen_shown(&scr, shown);
        if (memcmp(cpx, shown, sizeof cpx)) wrong++;
        if (n == 119) {
            arc_screen_wanted(&scr, px);
            behind = memcmp(cpx, px, sizeof px) != 0;
        }
    }
    CHECK(!wrong, "sprites: the console's picture isn't the one the screen thinks it shows, %d lists", wrong);
    CHECK(!behind, "sprites: still not the picture wanted 30 lists after the last change");
    CHECK(vdp_regs[1] == 0xE2, "R1 $%02x after sprites", vdp_regs[1]);
    // the heal: an attribute and a pattern a sprite shows read wrong, R1 as
    // the kernel's; all put right by the heal alone, the picture still
    const unsigned slot = vram[0x1B00 + 2] >> 2;
    vram[0x1B01] ^= 0x40;
    vram[0x3800 + 32 * slot + 5] ^= 0xFF;
    vdp_regs[1] = 0xE0;
    arc_heal_t h;
    arc_heal_init(&h);
    int fixed_at = -1;
    for (int n = 1; n <= 600 && fixed_at < 0; n++) {
        arc_heal_tables(&h, &scr, 32);
        const size_t m = arc_screen_pcm_list(&scr, list, p);
        const size_t len = arc_heal_list(&h, &scr, list, m);
        if (!run_list(list, len, &c)) {
            CHECK(0, "a healed list with sprites is malformed");
            return;
        }
        console_picture(cpx);
        console_sprites(cpx);
        arc_screen_wanted(&scr, px);
        if (!memcmp(cpx, px, sizeof px) && vdp_regs[1] == 0xE2) fixed_at = n;
    }
    CHECK(fixed_at > 0 && fixed_at <= 300, "sprites healed after %d lists", fixed_at);
    printf("lib/arcade: sprites: 120 lists right, healed in %d lists\n", fixed_at);
}

static void test_parts(void) {
    arc_parts_t pt;
    arc_parts_start(&pt, 4, 10000, 3);
    CHECK(arc_parts_idle(&pt) && !arc_parts_next(&pt, 0, 0), "no picture in hand");
    arc_parts_begin(&pt);
    // a list with 9 ms gone: a part (2 ms till timed) doesn't fit; three such lists, then one anyway
    int drawn = 0;
    for (int l = 0; l < 4; l++)
        while (arc_parts_next(&pt, 0, 9000)) {
            arc_parts_done(&pt, 9000 + 3000);
            drawn++;
            break;
        }
    CHECK(drawn == 1 && pt.us[0] == 3000 && pt.next == 1, "the stuck rule: %d parts, next %d", drawn, pt.next);
    // a list from 0: parts of 3 ms while they fit in 10 (part 0's 3 ms known, the rest 2 till timed)
    uint32_t now = 0;
    bool last = false;
    while (arc_parts_next(&pt, 0, now)) {
        now += 3000;
        last = arc_parts_done(&pt, now);
    }
    CHECK(pt.next == 4 && last && arc_parts_idle(&pt), "a list from 0: next %d", pt.next);
    arc_run_t r;
    arc_run_start(&r, 0, ARC_CYCLES_Q16(3000000), 2600, 4);
    arc_run_wait(&r);
    CHECK(r.since == 1, "arc_run_wait counts a list");
}

int main(void) {
    static arc_dac_t dac;
    test_lists();
    test_dac(&dac);
    test_screen(&dac);
    test_roms();
    test_run();
    test_black();
    test_heal(&dac);
    test_sprites(&dac);
    test_parts();
    if (fails) {
        printf("lib/arcade: %d FAILED\n", fails);
        return 1;
    }
    printf("lib/arcade: ok\n");
    return 0;
}
