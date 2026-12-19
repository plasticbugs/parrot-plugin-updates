// mappy_shim.c -- lib/wsg's proof against the Mappy plugin's own 15XX
// (prove.sh mpsnd builds it into the plugin's test/mp/mp_host.c): the
// plugin's src/mpsnd.c, its functions renamed orig_*, and lib/wsg get the
// same writes from the board, and every sum (mp_host's 48 kHz WAV) or every
// sample of the cart's (MPSND_PCM: mpsnd_pcm and wsg_pcm) must be the same.
// mpsnd.c makes a write from the tick it's given, MAME and lib/wsg from the
// tick after (README.md), so lib/wsg gets tick - 1; and mpsnd.c acts on the
// enable at its own tick, not from the last update, so lib/wsg is brought
// up to that tick first.
#include <stdio.h>
#include <stdlib.h>

#include "wsg/wsg.h"

void orig_mpsnd_init(const uint8_t *p);
int32_t orig_mpsnd_run(int n);
void orig_snd_write(uint64_t t, int r, uint8_t v);
void orig_snd_enable(uint64_t t, int on);
uint64_t mpsnd_tick(void);
void shim_pcm(int16_t a);

static wsg_t w;
static wsg_pcm_t p;
static unsigned long long calls, ticks, bad, loud, writes, enables, pcm_n, pcm_bad, pcm_loud;

static void report(void) {
	fprintf(stderr, "mappy_shim: %llu writes, %llu enables; %llu sums (%llu ticks, %llu not 0), %llu differ; "
		"%llu samples (%llu not 0), %llu differ; queue at most %u, dropped %u, late %u\n",
		writes, enables, calls, ticks, loud, bad, pcm_n, pcm_loud, pcm_bad, (unsigned)w.queue_max, (unsigned)w.dropped, (unsigned)w.late);
	if (bad || pcm_bad) _Exit(1);
}

void mpsnd_init(const uint8_t *prom) {
	orig_mpsnd_init(prom);
	wsg_init(&w, WSG_15XX, 24000, prom);
	wsg_pcm_init(&p, 192000ull * 60236, 100ull * 3579545, (float)100 * 3579545u / 60236, 15.0f);   // mpsnd.c's
	atexit(report);
}

void mp_snd_write(uint64_t t, int r, uint8_t v) {
	orig_snd_write(t, r, v);
	wsg_write(&w, t ? t - 1 : WSG_TIME_ZERO, r, v);
	writes++;
}

void mp_snd_enable(uint64_t t, int on) {
	orig_snd_enable(t, on);
	if (t) wsg_update(&w, t - 1);
	wsg_enable(&w, on != 0);
	enables++;
}

int32_t mpsnd_run(int n) {
	int32_t a = orig_mpsnd_run(n), s[2];
	wsg_run(&w, n, s);
	calls++;
	ticks += (unsigned long long)n;
	if (a) loud++;
	if (s[0] != a || s[1] != 0 || w.pos != mpsnd_tick()) {
		if (bad < 5) fprintf(stderr, "mappy_shim: tick %llu: mpsnd %d, lib/wsg %d\n", (unsigned long long)w.pos, (int)a, (int)s[0]);
		bad++;
	}
	return a;
}

void shim_pcm(int16_t a) {
	int16_t b;
	wsg_pcm(&w, &p, 2000.0f * 64.0f, &b, 1);   // MPSND_GAIN 2000, 64 a level
	pcm_n++;
	if (a) pcm_loud++;
	if (a != b || w.pos != mpsnd_tick()) {
		if (pcm_bad < 5) fprintf(stderr, "mappy_shim: sample %llu: mpsnd %d, lib/wsg %d\n", pcm_n, a, b);
		pcm_bad++;
	}
}
