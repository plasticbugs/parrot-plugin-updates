// cmpnet.c -- lib/resnet against MAME's own resnet.cpp (mameside.cpp),
// bit for bit: the scaler, every weight and output (as doubles), and
// combine_weights for every bit pattern. The boards first (taitosj,
// namcos86, galaga), then random networks. Prints each board's levels,
// and how far the nearest sum + 0.5 is from a whole number: any double
// arithmetic that errs by less gives the same levels (prove.sh).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "resnet/resnet.h"

double mame_weights(int minval, int maxval, double scaler, int c1, const int *r1, double *o1, int pd1, int pu1, int c2,
                    const int *r2, double *o2, int pd2, int pu2, int c3, const int *r3, double *o3, int pd3, int pu3);
double mame_outputs(int minval, int maxval, double scaler, int c1, const int *r1, double *o1, int pd1, int pu1, int c2,
                    const int *r2, double *o2, int pd2, int pu2, int c3, const int *r3, double *o3, int pd3, int pu3);
int mame_combine(const double *t, int n, const int *w);

typedef struct {
    int count, res[RESNET_MAX_RES], pd, pu;
} net_t;

static int fails;
static double margin = 1.0;             // the smallest distance of a board's sum + 0.5 from a whole number
#define CHECK(c, ...) \
    do { \
        if (!(c)) { \
            if (fails++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } \
        } \
    } while (0)

static int same(double a, double b) { return memcmp(&a, &b, sizeof a) == 0; }

// one call each way, the weights (outputs = 0) or the outputs (1); 1 if all the same
static int compare(int minval, int maxval, double scaler, const net_t *n, int outputs, double (*kit)[1 << RESNET_MAX_RES],
                   double *kit_scale, const char *what) {
    static double a[3][1 << RESNET_MAX_RES], b[3][1 << RESNET_MAX_RES];
    double sa, sb;
    if (!outputs) {
        sa = compute_resistor_weights(minval, maxval, scaler, n[0].count, n[0].res, a[0], n[0].pd, n[0].pu, n[1].count,
                                      n[1].res, a[1], n[1].pd, n[1].pu, n[2].count, n[2].res, a[2], n[2].pd, n[2].pu);
        sb = mame_weights(minval, maxval, scaler, n[0].count, n[0].res, b[0], n[0].pd, n[0].pu, n[1].count, n[1].res,
                          b[1], n[1].pd, n[1].pu, n[2].count, n[2].res, b[2], n[2].pd, n[2].pu);
    } else {
        sa = compute_resistor_net_outputs(minval, maxval, scaler, n[0].count, n[0].res, a[0], n[0].pd, n[0].pu,
                                          n[1].count, n[1].res, a[1], n[1].pd, n[1].pu, n[2].count, n[2].res, a[2],
                                          n[2].pd, n[2].pu);
        sb = mame_outputs(minval, maxval, scaler, n[0].count, n[0].res, b[0], n[0].pd, n[0].pu, n[1].count, n[1].res,
                          b[1], n[1].pd, n[1].pu, n[2].count, n[2].res, b[2], n[2].pd, n[2].pu);
    }
    int ok = same(sa, sb);
    CHECK(ok, "%s: scaler %a, MAME's %a", what, sa, sb);
    for (int i = 0; i < 3; i++) {
        const int m = outputs ? 1 << n[i].count : n[i].count;
        for (int k = 0; k < m && n[i].count > 0; k++) {
            const int e = same(a[i][k], b[i][k]);
            CHECK(e, "%s: net %d %s %d is %a, MAME's %a", what, i, outputs ? "output" : "weight", k, a[i][k], b[i][k]);
            ok &= e;
        }
        if (!outputs && n[i].count > 0 && n[i].count <= 8)
            for (int bits = 0; bits < 1 << n[i].count; bits++) {
                int w[8];
                for (int j = 0; j < n[i].count; j++) w[j] = bits >> j & 1;
                const int x = resnet_combine(a[i], n[i].count, w), y = mame_combine(b[i], n[i].count, w);
                CHECK(x == y, "%s: net %d bits %x give %d, MAME's %d", what, i, bits, x, y);
                ok &= x == y;
            }
    }
    if (kit) memcpy(kit, a, sizeof a);
    if (kit_scale) *kit_scale = sa;
    return ok;
}

// a board's weights, its levels printed (and the macro form checked)
static void board(const char *name, const net_t *n) {
    static double w[3][1 << RESNET_MAX_RES];
    double scale;
    compare(0, 255, -1.0, n, 0, w, &scale, name);
    printf("%s: scaler %a\n", name, scale);
    for (int i = 0; i < 3; i++) {
        if (n[i].count == 0) continue;
        printf("  net %d weights", i);
        for (int k = 0; k < n[i].count; k++) printf(" %a", w[i][k]);
        printf("\n  net %d levels ", i);
        for (int bits = 0; bits < 1 << n[i].count; bits++) {
            int b[8];
            double sum = 0;
            for (int j = 0; j < n[i].count; j++) b[j] = bits >> j & 1;
            for (int j = n[i].count - 1; j >= 0; j--) sum += w[i][j] * b[j];
            const double d = fabs(sum + 0.5 - floor(sum + 0.5 + 0.5));
            if (bits && d < margin) margin = d;
            printf(" %d", resnet_combine(w[i], n[i].count, b));
        }
        printf("\n");
    }
    if (n[0].count == 3) {
        const int x = combine_weights(w[0], 1, 0, 1), y = resnet_combine(w[0], 3, (const int[]){1, 0, 1});
        CHECK(x == y, "%s: combine_weights(w, 1, 0, 1) is %d, not %d", name, x, y);
    }
    if (n[0].count == 4) {
        const int x = combine_weights(w[0], 0, 1, 1, 0), y = resnet_combine(w[0], 4, (const int[]){0, 1, 1, 0});
        CHECK(x == y, "%s: combine_weights(w, 0, 1, 1, 0) is %d, not %d", name, x, y);
    }
}

static uint32_t seed = 12345;
static uint32_t rnd(void) {
    seed = seed * 1103515245u + 12345u;
    return seed >> 8;
}
static int resistor(void) {
    static const int e12[12] = {10, 12, 15, 18, 22, 27, 33, 39, 47, 56, 68, 82};
    if (rnd() % 16 == 0) return 0;      // (MAME leaves a 0 out)
    int r = e12[rnd() % 12];
    for (int d = (int)(rnd() % 5); d > 0; d--) r *= 10;   // 10 ohms to 820k
    return r;
}

int main(void) {
    // the boards
    const net_t taitosj[3] = {{3, {1000, 470, 270}, 0, 0}, {3, {1000, 470, 270}, 0, 0}, {3, {1000, 470, 270}, 0, 0}};
    const net_t namcos86[3] = {
        {4, {2200, 1000, 470, 220}, 0, 0}, {4, {2200, 1000, 470, 220}, 0, 0}, {4, {2200, 1000, 470, 220}, 0, 0}};
    const net_t galaga[3] = {{3, {1000, 470, 220}, 0, 0}, {3, {1000, 470, 220}, 0, 0}, {2, {470, 220}, 0, 0}};
    const net_t galaga_stars[3] = {{2, {470, 220}, 1000, 0}, {2, {470, 220}, 1000, 0}, {2, {470, 220}, 0, 0}};
    board("taitosj", taitosj);
    board("namcos86", namcos86);
    board("galaga", galaga);
    board("galaga stars", galaga_stars);
    printf("the nearest of the boards' sums + 0.5 to a whole number: %.3g away\n", margin);

    // random networks: counts 0 to 8 (18 now and then), pulldowns and
    // pullups, other ranges, a scaler given
    int cases = 0, same_all = 0;
    for (int t = 0; t < 20000; t++) {
        net_t n[3];
        memset(n, 0, sizeof n);
        for (int i = 0; i < 3; i++) {
            n[i].count = (int)(rnd() % 9);
            if (rnd() % 200 == 0) n[i].count = RESNET_MAX_RES;
            for (int k = 0; k < n[i].count; k++) n[i].res[k] = resistor();
            n[i].pd = rnd() % 3 ? 0 : resistor();
            n[i].pu = rnd() % 3 ? 0 : resistor();
        }
        if (!n[0].count && !n[1].count && !n[2].count) n[1].count = 1, n[1].res[0] = 470;
        static const int ranges[][2] = {{0, 255}, {0, 15}, {16, 235}, {-128, 127}, {0, 0x3ff}};
        const int r = (int)(rnd() % 5);
        const double scaler = rnd() % 4 ? -1.0 : (double)(rnd() % 1000) / 997.0;
        char what[64];
        snprintf(what, sizeof what, "random case %d", t);
        same_all += compare(ranges[r][0], ranges[r][1], scaler, n, 0, NULL, NULL, what);
        // the outputs form, up to 12 resistors a network (and 18 now and then)
        for (int i = 0; i < 3; i++)
            if (n[i].count > 12 && n[i].count != RESNET_MAX_RES) n[i].count = 12;
        same_all += compare(ranges[r][0], ranges[r][1], scaler, n, 1, NULL, NULL, what);
        cases += 2;
    }
    printf("random networks: %d of %d calls the same, bit for bit\n", same_all, cases);
    printf(fails ? "cmpnet: %d FAILED\n" : "cmpnet: ok\n", fails);
    return fails != 0;
}
