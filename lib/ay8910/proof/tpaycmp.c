// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// tpaycmp.c -- lib/ay8910 beside the Time Pilot plugin's own AY code
// (parrot-plugin-timeplt, src/tpay.c), on Time Pilot's writes as MAME made
// them (compare.sh timeplt's ay.log). Built with that src/ on the include
// path (README.md has the command):
//
//   tpaycmp LOG ticks     each tick: tpay_ref_tick's six outputs against
//                         two chips' ay8910_tick
//   tpaycmp LOG means     bins of 19 ticks: tpay_mean against ay8910_run
//
// A write's tick is MAME's, as replay.c works it out.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ay8910/ay8910.h"
#include "tpay.h"

void tp_ay_write(uint64_t tick, int chip, int reg, uint8_t value);

#define RATE 223721u                    // 1,789,772 Hz / 8
#define BIN 19

static ay8910_t ay[2];
static int means;
static uint64_t end;
static long ticks, bad, bins;
static double worst;

static uint64_t ticks_at(uint64_t s, uint64_t atto) {
    return s * RATE + (uint64_t)(((unsigned __int128)atto * RATE) / 1000000000000000000ull);
}

static double absd(double x) { return x < 0 ? -x : x; }

// both made up to (not including) tick upto
static void make_to(uint64_t upto) {
    if (upto > end) upto = end;
    if (!means) {
        while (tpay.tick < upto) {
            float a[6], b[6];
            tpay_ref_tick(a);
            ay8910_tick(&ay[0], b);
            ay8910_tick(&ay[1], b + 3);
            for (int i = 0; i < 6; i++)
                if (a[i] != b[i]) bad++;
            ticks++;
        }
        return;
    }
    while (tpay.tick + BIN <= upto) {
        float a[6], s[6] = {0, 0, 0, 0, 0, 0};
        tpay_mean(BIN, a);
        ay8910_run(&ay[0], BIN, s);
        ay8910_run(&ay[1], BIN, s + 3);
        for (int i = 0; i < 6; i++) {
            double d = absd((double)a[i] - (double)s[i] / BIN);
            if (d > worst) worst = d;
        }
        bins++;
    }
}

int main(int argc, char **argv) {
    if (argc != 3 || (strcmp(argv[2], "ticks") && strcmp(argv[2], "means"))) {
        fprintf(stderr, "usage: tpaycmp LOG ticks|means\n");
        return 2;
    }
    means = !strcmp(argv[2], "means");
    FILE *f = fopen(argv[1], "r");
    if (!f) return 2;
    // the end: the log's last time
    unsigned long long s, atto;
    char tag[8];
    unsigned addr, data;
    while (fscanf(f, "%llu %llu %7s %x %x", &s, &atto, tag, &addr, &data) == 5) end = ticks_at(s, atto);
    rewind(f);

    tpay_reset();
    ay8910_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.clock = RATE * 8;
    cfg.flags = AY8910_LEGACY_OUTPUT;
    ay8910_init(&ay[0], &cfg);
    ay8910_init(&ay[1], &cfg);
    uint64_t ws = 0;                    // MAME's write_sample (one CPU writes both chips, so one serves)
    while (fscanf(f, "%llu %llu %7s %x %x", &s, &atto, tag, &addr, &data) == 5) {
        int zero = s == 0 && atto == 0;
        uint64_t idx = ticks_at(s, atto);
        if (!strcmp(tag, "U")) {
            if (!zero && idx + 1 > ws) ws = idx + 1;
            continue;
        }
        int page = (int)(addr >> 12);   // 4 ay1's data, 5 its address, 6 ay2's data, 7 its address
        if (page < 4 || page > 7) continue;
        ay8910_t *c = &ay[page >= 6];
        if (page == 5 || page == 7) {
            ay8910_address_w(c, (uint8_t)data);
            continue;
        }
        if (!c->active) continue;
        int r = c->latch;
        if (r == 13 || c->regs[r] != data)
            if (!zero && idx + 1 > ws) ws = idx + 1;
        make_to(ws);
        tp_ay_write(ws, page >= 6, r, (uint8_t)data);
        ay8910_data_w(c, ws, (uint8_t)data);
    }
    fclose(f);
    make_to(end);
    if (!means) printf("ticks: %ld of six outputs, %ld unlike tpay's\n", ticks, bad);
    else printf("means: %ld bins of %d, worst difference %.3g of MAME's 1.0\n", bins, BIN, worst);
    return bad ? 1 : 0;
}
