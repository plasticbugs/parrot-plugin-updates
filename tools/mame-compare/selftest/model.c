// model.c -- the made-up board of selftest.desc, written with mame_compare.h
// as a board model on the Mac would. fake_mame.lua is the same board inside
// a fake MAME. The options put in one kind of difference each, for
// selftest.sh to see compare.py catch it (or let it pass).
//
//   model OUTDIR [-script FILE] [-glitch F] [-lasting F] [-burst F] [-reg F]
//         [-pixel F] [-tapdata K] [-taptime K] [-tapframe K] [-early]
//         [-video] [-pen F] [-entry F] [-bgdata K] [-rot N [-flipx]]
//
// -glitch: one RAM byte wrong in frame F only; -lasting: in F and F+1;
// -burst: three bytes in F; -reg: the main CPU's PC in F; -pixel: a pixel
// in frame F's picture; -tapdata, -taptime: the Kth write's data or time;
// -tapframe: the Kth write logged in the next frame, at the same time (a
// write on the other side of a frame's end);
// -early: the script's events applied before their frame runs (the pitfall
// README.md describes), not after.
//
// -video: the record of selftest.desc with video.desc's lines after it (the
// save-state items, the palette, the background writes' tap and the image
// rebuilt from them). -pen: a pen's colour wrong in frames F and F+1;
// -entry: an item's entry wrong in frame F only; -bgdata: the Kth
// background write's data.
//
// -rot: model.rot beside model.pix (mc_pix_rot), as MAME's mame.rot for a
// system turned N degrees (-flipx: then mirrored).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mame_compare.h"

#define FRAMES 12
#define PIXEVERY 4
#define W 6
#define H 4

static unsigned in0;                    // :IN0 as the fields hold it, 1 pressed

static void input(const char *name, unsigned v) {
    if (!strcmp(name, "in0")) in0 = mc_apply(in0, 0x03, v);    // the description's input: masks 01 02
    else if (!strcmp(name, ":IN0")) in0 = v & 0x83;             // the port by its tag: every field (01 02 80)
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: model OUTDIR [options]\n");
        return 2;
    }
    const char *dir = argv[1], *script = NULL;
    int glitch = 0, lasting = 0, burst = 0, reg = 0, pixel = 0, tapdata = 0, taptime = 0, tapframe = 0, early = 0;
    int video = 0, pen = 0, entry = 0, bgdata = 0, rot = -1, flipx = 0;
    for (int i = 2; i < argc; i++) {
        int *opt = !strcmp(argv[i], "-glitch")    ? &glitch
                   : !strcmp(argv[i], "-lasting") ? &lasting
                   : !strcmp(argv[i], "-burst")   ? &burst
                   : !strcmp(argv[i], "-reg")     ? &reg
                   : !strcmp(argv[i], "-pixel")   ? &pixel
                   : !strcmp(argv[i], "-tapdata") ? &tapdata
                   : !strcmp(argv[i], "-taptime") ? &taptime
                   : !strcmp(argv[i], "-tapframe") ? &tapframe
                   : !strcmp(argv[i], "-pen")     ? &pen
                   : !strcmp(argv[i], "-entry")   ? &entry
                   : !strcmp(argv[i], "-bgdata")  ? &bgdata
                   : !strcmp(argv[i], "-rot")     ? &rot
                                                  : NULL;
        if (opt && i + 1 < argc) *opt = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-script") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "-early")) early = 1;
        else if (!strcmp(argv[i], "-video")) video = 1;
        else if (!strcmp(argv[i], "-flipx")) flipx = 1;
        else {
            fprintf(stderr, "model: what is %s?\n", argv[i]);
            return 2;
        }
    }
    mc_script_t s;
    if (mc_script_load(script, &s)) {
        fprintf(stderr, "model: can't read %s\n", script);
        return 1;
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/model.dump", dir);
    FILE *dump = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/model.pix", dir);
    FILE *pix = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/model.taps", dir);
    FILE *taps = fopen(path, "wb");
    if (!dump || !pix || !taps) {
        fprintf(stderr, "model: can't write in %s\n", dir);
        return 1;
    }
    snprintf(path, sizeof path, "%s/model.pix", dir);
    if (rot >= 0 && mc_pix_rot(path, (unsigned)rot, flipx, 0) != 0) {
        fprintf(stderr, "model: can't write model.rot in %s\n", dir);
        return 1;
    }
    uint8_t ram[256], io[16], snd[64], pal[16], regs[4] = {0, 0, 0, 0};
    int nwrite = 0, nbg = 0;
    // the video parts: the driver's items, the palette, the background's writes
    uint8_t scroll[3];
    uint16_t words[5];
    uint32_t pens[8], indirect[4];
    static uint8_t bg_img[0x40];
    mc_written_t bg = {0xC000, 0xC03F, bg_img};
    mc_written_fill(&bg, 0x55);
    for (uint32_t f = 1; f <= FRAMES; f++) {
        if (early)
            for (int i = 0; i < s.n; i++)
                if (s.ev[i].frame == f) input(s.ev[i].name, s.ev[i].value);
        // ---- the frame runs: the sound CPU's writes (the log), then the state at its end
        for (unsigned k = 0; k < 5; k++) {
            const unsigned a = k < 4 ? 0x4000 + k : 0x4010;             // (the last one outside the tap)
            if (a > 0x4003) continue;
            nwrite++;
            unsigned d = (f * 11 + k) & 0xFF;
            int64_t at = (int64_t)(k + 1) * 1000 + f;
            if (nwrite == tapdata) d ^= 1;
            if (nwrite == taptime) at += 3000000000000LL;               // 3 us
            mc_tap_at(taps, "sound", nwrite == tapframe ? f : f - 1, a, d, (int64_t)f - 1, at);
            regs[a - 0x4000] = (uint8_t)d;
        }
        for (unsigned k = 0; video && k < 3; k++) {                    // the background's writes
            const unsigned a = 0xC000 + ((f * 13 + k * 7) & 0x3F);
            unsigned d = (f * 29 + k) & 0xFF;
            if (++nbg == bgdata) d ^= 0x10;
            mc_tap_at(taps, "bg", f - 1, a, d, (int64_t)f - 1, (int64_t)(k + 1) * 2000 + f);
            mc_written_put(&bg, a, d);
        }
        for (int i = 0; i < 3; i++) scroll[i] = (uint8_t)(f * 3 + i);
        for (int i = 0; i < 5; i++) words[i] = (uint16_t)(f * 257 + i * 1000);
        for (int i = 0; i < 8; i++) pens[i] = ((f * 16 + i * 32) & 0xFF) << 16 | ((uint32_t)(i * 40) & 0xFF) << 8 | ((f + i) & 0xFF);
        for (int i = 0; i < 4; i++) indirect[i] = (i * 0x111111u + f) & 0xFFFFFF;
        if (f == (uint32_t)pen || (pen && f == (uint32_t)pen + 1)) pens[2] ^= 0x010000;
        if (f == (uint32_t)entry) words[2] ^= 0x0100;
        for (int i = 0; i < 256; i++) ram[i] = (uint8_t)(f * 7 + i * 13 + in0);
        for (int i = 0; i < 16; i++) io[i] = (uint8_t)((f + i) ^ 0x5A);
        for (int i = 0; i < 64; i++) snd[i] = (uint8_t)(f * 3 + i);
        for (int i = 0; i < 16; i++) pal[i] = (uint8_t)(f * 5 + i * 17);
        if (f == (uint32_t)glitch || (lasting && (f == (uint32_t)lasting || f == (uint32_t)lasting + 1))) ram[0x40] ^= 0x80;
        if (f == (uint32_t)burst) { ram[0x10] ^= 1; ram[0x11] ^= 1; ram[0x12] ^= 1; }
        unsigned pc = (0x1000 + f * 3) & 0xFFFF;
        if (f == (uint32_t)reg) pc ^= 0x0100;
        // ---- the frame's end (frame_done): the picture, the events, the record
        if (f % PIXEVERY == 0) {
            uint32_t rgb[W * H];
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                    rgb[y * W + x] = ((f + x) & 0xFF) << 16 | ((uint32_t)(y * 40) & 0xFF) << 8 | ((x * y + f) & 0xFF);
            if (f == (uint32_t)pixel) rgb[5] ^= 0x000100;
            mc_pix(pix, f, W, H, rgb);
        }
        if (!early)
            for (int i = 0; i < s.n; i++)
                if (s.ev[i].frame == f) input(s.ev[i].name, s.ev[i].value);
        mc_begin(dump, "STFR", f);
        mc_bytes(dump, ram, sizeof ram);
        mc_bytes(dump, io, sizeof io);
        mc_bytes(dump, snd, sizeof snd);
        mc_bytes(dump, regs, sizeof regs);
        mc_bytes(dump, pal, sizeof pal);
        mc_u16(dump, pc);
        mc_u8(dump, f);
        mc_u8(dump, 0x50 | (f & 0x0F));
        mc_u16(dump, 0x2000 + f);
        mc_u16(dump, 0x83FF - (f & 0xFF));
        if (video) {                    // video.desc's parts, in its order
            mc_entries(dump, scroll, 1, 3);
            mc_entries(dump, words + 1, 2, 3);
            mc_palette(dump, pens, 8);
            mc_palette(dump, indirect, 4);
            mc_written_dump(dump, &bg);
        }
    }
    fclose(dump);
    fclose(pix);
    fclose(taps);
    mc_script_free(&s);
    return 0;
}
