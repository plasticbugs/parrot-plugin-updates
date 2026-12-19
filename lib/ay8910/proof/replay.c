// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// replay.c -- proof/compare.sh's other half: MAME's AY writes (aytap.lua's
// log) replayed through lib/ay8910, and each chip's output set beside
// MAME's own stream (aytap.lua's sound hook), sample by sample with
// ay8910_tick and bin by bin with ay8910_run.
//
//   replay LOG HOOKDIR [-bin N] [-gate TAG:ADDR:BIT] [-small] CHIP...
//   CHIP: NAME:TYPE:FLAGS:CLOCK:LOAD:TAG:AMASK:AVAL:DMASK:DVAL
//     NAME   the hook files' name: the tag's last part (ay1 for :ay1 or :timeplt_audio:ay1)
//     TYPE   ay or ym; FLAGS MAME's set_flags (hex); CLOCK Hz; LOAD ohms (0: 1000)
//     TAG    the log's tag for the CPU that writes it, then two address
//            matches (hex): (address & AMASK) == AVAL is its address port,
//            (address & DMASK) == DVAL its data port
//   -gate    a write there whose bit changes calls set_output_gain on
//            every chip, which brings each stream up to date
//   -bin     ticks a bin for ay8910_run (default 31)
//   -dump    the writes the queues get, for bench.c: 8 bytes each (the
//            tick, little-endian, then the chip, the register and the value)
//   -small   single-output chips with the small table (table3d_small), for
//            the chips after it (built with -DAY8910_SMALL_3D=1)
//
// A write's tick is MAME's: a changed value (or the shape) brings the
// stream up to the sample at the writer's local time, floor(t x rate),
// and the write is heard from the next. A stream already made further
// takes it from there instead: by the sound manager's update (50 a second,
// the log's U lines) when the writing CPU's timeslice ended early, or by
// another CPU's set_output_gain.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ay8910/ay8910.h"

#define MAXCHIPS 8

typedef struct {
    char name[32], tag[8];
    unsigned amask, aval, dmask, dval;
    ay8910_t tk, rn;                    // ticked; run in bins
    float tab[AY8910_TABLE3D_N];
    uint64_t ws;                        // MAME's write_sample: the next sample its stream makes
    FILE *hook[3];
    long samples;                       // in MAME's hook files
    long bad, compared, bins, badbins;
    double maxdiff, maxbin;
    long first_bad;
    float binsum[3];
    double hooksum[3];
} chip_t;

static chip_t chips[MAXCHIPS];
static int nchips, bin = 31, small;
static FILE *dump;

static uint64_t ticks_at(uint64_t s, uint64_t atto, uint32_t rate) {
    return s * rate + (uint64_t)(((unsigned __int128)atto * rate) / 1000000000000000000ull);
}

// MAME's samples up to (not including) tick `upto`, beside the lib's
static void make_to(chip_t *c, uint64_t upto) {
    int nout = ay8910_outputs(&c->tk);
    while (c->tk.tick < upto && (long)c->tk.tick < c->samples) {
        float o[3], m[3];
        long i = (long)c->tk.tick;
        ay8910_tick(&c->tk, o);
        for (int x = 0; x < nout; x++) {
            if (fread(&m[x], 4, 1, c->hook[x]) != 1) m[x] = 0;
            double d = (double)o[x] - (double)m[x];
            if (d < 0) d = -d;
            if (d != 0) {
                if (!c->bad) c->first_bad = i;
                c->bad++;
            }
            if (d > c->maxdiff) c->maxdiff = d;
            c->hooksum[x] += m[x];
        }
        c->compared++;
        // the runs: a bin each time the ticks reach one (MAME's sums kept beside)
        if (c->tk.tick % (uint64_t)bin == 0) {
            float s[3] = {0, 0, 0};
            ay8910_run(&c->rn, bin, s);
            for (int x = 0; x < nout; x++) {
                double d = (double)s[x] - c->hooksum[x];
                double scale = (c->hooksum[x] < 0 ? -c->hooksum[x] : c->hooksum[x]) + bin;
                if (d < 0) d = -d;
                if (d / scale > c->maxbin) c->maxbin = d / scale;
                if (d / scale > 1e-5) c->badbins++;
                c->hooksum[x] = 0;
            }
            c->bins++;
        }
    }
}

static int parse_chip(const char *spec, chip_t *c) {
    char type[8];
    unsigned flags, clock, load;
    if (sscanf(spec, "%31[^:]:%7[^:]:%x:%u:%u:%7[^:]:%x:%x:%x:%x", c->name, type, &flags, &clock, &load, c->tag,
               &c->amask, &c->aval, &c->dmask, &c->dval) != 10)
        return 0;
    ay8910_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.clock = clock;
    cfg.type = (uint8_t)(strcmp(type, "ym") ? AY8910_AY : AY8910_YM);
    cfg.flags = (uint8_t)flags;
    cfg.res_load[0] = cfg.res_load[1] = cfg.res_load[2] = (uint16_t)load;
#if AY8910_SMALL_3D
    if (small) cfg.table3d_small = c->tab;
    else
#endif
        cfg.table3d = c->tab;
    ay8910_init(&c->tk, &cfg);
    ay8910_init(&c->rn, &cfg);
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: replay LOG HOOKDIR [-bin N] [-gate TAG:ADDR:BIT] [-small] CHIP...\n");
        return 2;
    }
    const char *logname = argv[1], *hookdir = argv[2];
    char gate_tag[8] = "";
    unsigned gate_addr = 0, gate_bit = 0;
    int gate = -1;
    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "-bin") && i + 1 < argc) {
            bin = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "-dump") && i + 1 < argc) {
            dump = fopen(argv[++i], "wb");
            if (!dump) return 2;
        } else if (!strcmp(argv[i], "-small")) {
            if (!AY8910_SMALL_3D) {
                fprintf(stderr, "replay: -small needs a build with -DAY8910_SMALL_3D=1\n");
                return 2;
            }
            small = 1;
        } else if (!strcmp(argv[i], "-gate") && i + 1 < argc) {
            if (sscanf(argv[++i], "%7[^:]:%x:%u", gate_tag, &gate_addr, &gate_bit) != 3) return 2;
            gate = 0;                   // (the board starts muted: MAME's reset sets the gains to 0)
        } else {
            if (nchips == MAXCHIPS || !parse_chip(argv[i], &chips[nchips])) {
                fprintf(stderr, "replay: what is %s?\n", argv[i]);
                return 2;
            }
            nchips++;
        }
    }
    for (int k = 0; k < nchips; k++) {
        chip_t *c = &chips[k];
        for (int x = 0; x < ay8910_outputs(&c->tk); x++) {
            char path[1024];
            snprintf(path, sizeof path, "%s/%s.%d.f32", hookdir, c->name, x);
            c->hook[x] = fopen(path, "rb");
            if (!c->hook[x]) {
                fprintf(stderr, "replay: no %s\n", path);
                return 2;
            }
            fseek(c->hook[x], 0, SEEK_END);
            c->samples = ftell(c->hook[x]) / 4;
            fseek(c->hook[x], 0, SEEK_SET);
        }
    }
    FILE *log = fopen(logname, "r");
    if (!log) return 2;
    unsigned long long s, atto;
    char tag[8];
    unsigned addr, data;
    long lines = 0, writes = 0;
    while (fscanf(log, "%llu %llu %7s %x %x", &s, &atto, tag, &addr, &data) == 5) {
        lines++;
        int zero = s == 0 && atto == 0;     // (MAME makes no samples at time 0)
        if (!strcmp(tag, "U")) {        // the sound manager's update: every stream to now
            for (int k = 0; k < nchips; k++) {
                uint64_t idx = ticks_at(s, atto, chips[k].tk.rate);
                if (!zero && idx + 1 > chips[k].ws) chips[k].ws = idx + 1;
            }
            continue;
        }
        if (gate >= 0 && !strcmp(tag, gate_tag) && addr == gate_addr) {
            int g = (int)((data >> gate_bit) & 1);
            if (g != gate) {
                gate = g;
                for (int k = 0; k < nchips; k++) {
                    uint64_t idx = ticks_at(s, atto, chips[k].tk.rate);
                    if (!zero && idx + 1 > chips[k].ws) chips[k].ws = idx + 1;
                }
            }
        }
        for (int k = 0; k < nchips; k++) {
            chip_t *c = &chips[k];
            if (strcmp(tag, c->tag)) continue;
            if ((addr & c->amask) == c->aval) {
                ay8910_address_w(&c->tk, (uint8_t)data);
                ay8910_address_w(&c->rn, (uint8_t)data);
            } else if ((addr & c->dmask) == c->dval && c->tk.active) {
                int r = c->tk.latch;
                if (r == 13 || c->tk.regs[r] != data) {
                    uint64_t idx = ticks_at(s, atto, c->tk.rate);
                    if (!zero && idx + 1 > c->ws) c->ws = idx + 1;
                    if (dump && r < 14) {
                        uint8_t b[8] = {(uint8_t)c->ws, (uint8_t)(c->ws >> 8), (uint8_t)(c->ws >> 16), (uint8_t)(c->ws >> 24),
                                        (uint8_t)k, (uint8_t)r, (uint8_t)data, 0};
                        fwrite(b, 8, 1, dump);
                    }
                }
                make_to(c, c->ws);      // (the queues hold only what is ahead)
                ay8910_data_w(&c->tk, c->ws, (uint8_t)data);
                ay8910_data_w(&c->rn, c->ws, (uint8_t)data);
                writes++;
            }
        }
    }
    fclose(log);
    if (dump) fclose(dump);
    int ok = 1;
    for (int k = 0; k < nchips; k++) {
        chip_t *c = &chips[k];
        make_to(c, (uint64_t)c->samples);
        printf("%-6s %ld samples (%.1f s), %ld unlike MAME's (max diff %.3g)", c->name, c->compared,
               (double)c->compared / c->tk.rate, c->bad, c->maxdiff);
        if (c->bad) printf(" first at %ld", c->first_bad);
        printf("; %ld runs of %d, worst %.2g of the sum\n", c->bins, bin, c->maxbin);
        if (c->bad || c->badbins || c->tk.early) ok = 0;
    }
    printf("%ld log lines, %ld data writes\n", lines, writes);
    return ok ? 0 : 1;
}
