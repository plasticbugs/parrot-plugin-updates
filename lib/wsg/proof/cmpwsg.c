// cmpwsg.c -- lib/wsg's proof (prove.sh runs it): lib/wsg against MAME's
// own samples of a Namco WSG.
//
//   cmpwsg 3voice|15xx|cus30 CLOCK PROM|- LATCH log.txt samples.f32
//
// log.txt (wsglog.lua): "W tick reg data" a register write, "V tick offset
// data" a CUS30 wave RAM write, "R tick reg data" a register 5 read and
// what MAME gave, "E tick on" the sound enable; tick is MAME's sample index
// at it. samples.f32: the chip's stream as MAME made it (192 kHz floats).
// LATCH 1: the enable is a 74LS259's output, which its reset clears at
// time 0. The sound manager's update every 1/50 s goes in as MAME makes
// it. Two chips get the same: one made with wsg_run over runs of random
// length, one with wsg_tick, and both are checked against MAME's samples
// times MIX_RES (whole numbers: MAME adds each voice as v / MIX_RES).
// Exits 1 on a difference.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wsg/wsg.h"

static wsg_t a, b;
static float *ms;
static long ns, bad, notint, loud, runs;
static double maxfrac;
static uint64_t seed = 1;

// the sound up to `upto` (MAME's samples so far at most), both ways
static void catch_up(uint64_t upto) {
	if (upto > (uint64_t)ns) upto = (uint64_t)ns;
	while (a.pos < upto) {
		seed = seed * 6364136223846793005ull + 1442695040888963407ull;
		uint64_t n = 1 + (seed >> 33) % 300;
		if (n > upto - a.pos) n = upto - a.pos;
		long want = 0, from = (long)a.pos;
		for (long i = 0; i < (long)n; i++) {
			double x = (double)ms[from + i] * a.mix_res;
			long r = lrint(x);
			double fr = fabs(x - (double)r);
			if (fr > maxfrac) maxfrac = fr;
			if (fr > 0.01) notint++;
			if (r) loud++;
			int32_t s[2];
			wsg_tick(&b, s);
			if (s[0] != r && bad++ < 5) printf("tick %ld: wsg_tick %d, MAME %ld\n", from + i, (int)s[0], r);
			want += r;
		}
		int32_t got[2];
		wsg_run(&a, (int)n, got);
		runs++;
		if (got[0] != want && bad++ < 5) printf("run of %llu at %ld: %d, MAME %ld\n", (unsigned long long)n, from, (int)got[0], want);
	}
}

static void update_both(uint64_t t) {
	wsg_update(&a, t);
	wsg_update(&b, t);
}

int main(int argc, char **argv) {
	if (argc < 7) {
		fprintf(stderr, "cmpwsg 3voice|15xx|cus30 CLOCK PROM|- LATCH log.txt samples.f32\n");
		return 2;
	}
	int type = !strcmp(argv[1], "3voice") ? WSG_3VOICE : !strcmp(argv[1], "15xx") ? WSG_15XX : WSG_CUS30;
	uint8_t prom[256], *pp = NULL;
	if (strcmp(argv[3], "-")) {
		FILE *f = fopen(argv[3], "rb");
		if (!f || fread(prom, 1, 256, f) != 256) return 2;
		fclose(f);
		pp = prom;
	}
	FILE *lf = fopen(argv[5], "r"), *sf = fopen(argv[6], "rb");
	if (!lf || !sf) return 2;
	fseek(sf, 0, SEEK_END);
	ns = ftell(sf) / 4;
	fseek(sf, 0, SEEK_SET);
	ms = malloc((size_t)ns * 4);
	if (!ms || fread(ms, 4, (size_t)ns, sf) != (size_t)ns) return 2;
	wsg_init(&a, type, (uint32_t)atol(argv[2]), pp);
	wsg_init(&b, type, (uint32_t)atol(argv[2]), pp);
	if (atoi(argv[4])) {
		wsg_enable(&a, false);
		wsg_enable(&b, false);
	}
	int nw = 0, nv = 0, nr = 0, rbad = 0, ne = 0;
	uint64_t next50 = a.rate / 50;
	char line[128];
	while (fgets(line, sizeof line, lf)) {
		char kind;
		unsigned long long tick;
		int off, data = 0;
		if (sscanf(line, "%c %llu %d %d", &kind, &tick, &off, &data) < 3) continue;
		for (; next50 <= tick; next50 += a.rate / 50) update_both(next50);
		if (a.qt - a.qh > WSG_QUEUE - 8) catch_up(a.synced);
		switch (kind) {
		case 'W':
			wsg_write(&a, tick, off, (uint8_t)data);
			wsg_write(&b, tick, off, (uint8_t)data);
			nw++;
			break;
		case 'V':
			wsg_wave_write(&a, off, (uint8_t)data);
			wsg_wave_write(&b, off, (uint8_t)data);
			nv++;
			break;
		case 'E':
			wsg_enable(&a, off != 0);
			wsg_enable(&b, off != 0);
			ne++;
			break;
		case 'R': {
			uint8_t x = wsg_read(&a, tick, off), y = wsg_read(&b, tick, off);
			nr++;
			if ((x != data || y != data) && rbad++ < 5) printf("read %02x at %llu: %u %u, MAME %d\n", off, tick, x, y, data);
			break;
		}
		default:
			break;
		}
	}
	for (; next50 < (uint64_t)ns; next50 += a.rate / 50) update_both(next50);
	catch_up((uint64_t)ns);
	printf("cmpwsg %s: %d writes, %d wave RAM writes, %d enables, %d reads (%d differ); %llu ticks (%.1f s), %ld with sound, "
		"in %ld runs: %ld differ; late %u, dropped %u; MAME's samples x %u within %.2g of whole numbers (%ld not)\n",
		argv[1], nw, nv, ne, nr, rbad, (unsigned long long)a.pos, (double)a.pos / a.rate, loud, runs, bad, (unsigned)a.late, (unsigned)a.dropped,
		(unsigned)a.mix_res, maxfrac, notint);
	return bad || notint || rbad ? 1 : 0;
}
