// lib/resnet/test.c -- lib/resnet's host test (lib/test.sh): MAME 0.288's
// own numbers for real boards (from proof/prove.sh nets, as hex doubles),
// combine_weights, and the calls MAME stops on.
#include <stdio.h>
#include <string.h>

#include "resnet/resnet.h"

static int fails;
#define CHECK(c, ...) \
    do { \
        if (!(c)) { \
            fails++; \
            printf("FAIL: " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

static void same(const char *what, const double *got, const double *want, int n) {
    for (int i = 0; i < n; i++) CHECK(got[i] == want[i], "%s %d: %a, MAME's %a", what, i, got[i], want[i]);
}

static void levels(const char *what, const double *w, int n, const int *want) {
    for (int bits = 0; bits < 1 << n; bits++) {
        int b[8];
        for (int j = 0; j < n; j++) b[j] = bits >> j & 1;
        const int got = resnet_combine(w, n, b);
        CHECK(got == want[bits], "%s level %d: %d, MAME's %d", what, bits, got, want[bits]);
    }
}

int main(void) {
    // 1. taitosj (Jungle King): 1000, 470, 270, no pull-up or pull-down
    {
        static const int res[3] = {1000, 470, 270};
        static const double want[3] = {0x1.2a9f67deaa1f5p+5, 0x1.3daf06ffd6ef1p+6, 0x1.1480a2886a00ap+7};
        static const int lv[8] = {0, 37, 79, 117, 138, 176, 218, 255};
        double r[3], g[3], b[3];
        const double s = compute_resistor_weights(0, 255, -1.0, 3, res, r, 0, 0, 3, res, g, 0, 0, 3, res, b, 0, 0);
        CHECK(s == 0x1.fffffffebe195p-1, "taitosj scaler %a", s);
        same("taitosj red", r, want, 3);
        same("taitosj green", g, want, 3);
        same("taitosj blue", b, want, 3);
        levels("taitosj", r, 3, lv);
        CHECK(combine_weights(g, 1, 0, 1) == 176 && combine_weights(b, 0, 1, 1) == 218 && combine_weights(r, 1, 1, 1) == 255,
              "combine_weights on taitosj");
    }
    // 2. namcos86 (Rolling Thunder and the rest): 2200, 1000, 470, 220
    {
        static const int res[4] = {2200, 1000, 470, 220};
        static const double want[4] = {0x1.c85aa777ef7dfp+3, 0x1.f5fd51c69f683p+4, 0x1.0b04055c61e92p+6,
                                       0x1.1d38a8a17c268p+7};
        static const int lv[16] = {0, 14, 31, 46, 67, 81, 98, 112, 143, 157, 174, 188, 209, 224, 241, 255};
        double r[4], g[4], b[4];
        const double s = compute_resistor_weights(0, 255, -1.0, 4, res, r, 0, 0, 4, res, g, 0, 0, 4, res, b, 0, 0);
        CHECK(s == 0x1.fffffffde2e1p-1, "namcos86 scaler %a", s);
        same("namcos86 red", r, want, 4);
        same("namcos86 blue", b, want, 4);
        levels("namcos86", g, 4, lv);
        CHECK(combine_weights(r, 0, 1, 1, 0) == 98, "combine_weights on namcos86");
    }
    // 3. galaga's stars: a pull-down on two of the three networks, and a
    //    network of two
    {
        static const int res[3] = {1000, 470, 220};
        static const double want_rg[2] = {0x1.1ad55817cf9abp+6, 0x1.2e1e127542171p+7};
        static const double want_b[2] = {0x1.4537a6f5cc782p+6, 0x1.5b642c8519c3fp+7};
        static const int lv_rg[4] = {0, 71, 151, 222}, lv_b[4] = {0, 81, 174, 255};
        double r[2], g[2], b[2];
        const double s = compute_resistor_weights(0, 255, -1.0, 2, &res[1], r, res[0], 0, 2, &res[1], g, res[0], 0, 2,
                                                  &res[1], b, 0, 0);
        CHECK(s == 1.0, "galaga stars scaler %a", s);
        same("galaga stars red", r, want_rg, 2);
        same("galaga stars green", g, want_rg, 2);
        same("galaga stars blue", b, want_b, 2);
        levels("galaga stars red", r, 2, lv_rg);
        levels("galaga stars blue", b, 2, lv_b);
    }
    // 4. a scaler given, with a pull-up and a pull-down; one network alone
    {
        static const int res[3] = {1000, 470, 220};
        static const double want[3] = {0x1.79c02ef210233p+4, 0x1.275e70f676d4cp+5, 0x1.05d994e7cb2fap+6};
        double w[3];
        const double s = compute_resistor_weights(0, 255, 0.5, 3, res, w, 470, 1000, 0, NULL, NULL, 0, 0, 0, NULL, NULL, 0, 0);
        CHECK(s == 0.5, "a given scaler comes back: %a", s);
        same("pull-up and pull-down", w, want, 3);
    }
    // 5. compute_resistor_net_outputs: every input's output
    {
        static const int a[3] = {1000, 470, 220}, b[2] = {470, 220};
        static const double want_a[8] = {0x1.d570026f4bf97p+4, 0x1.23991d36b178fp+5, 0x1.758624e808309p+5,
                                         0x1.d556e5a9070e6p+5, 0x1.4dd79f62cb962p+6, 0x1.bb88be8195667p+6,
                                         0x1.45b0131d80c57p+7, 0x1.fdfffffffffffp+7};
        static const double want_b[4] = {0x0p+0, 0x1.59af6bac6f825p+3, 0x1.24c60c9e07054p+5, 0x1.bb88be83db3cbp+6};
        double oa[8], ob[4];
        const double s = compute_resistor_net_outputs(0, 255, -1.0, 3, a, oa, 0, 470, 2, b, ob, 1000, 1000, 0, NULL, NULL, 0, 0);
        CHECK(s == 0x1.215cfdc05e6c8p+0, "outputs scaler %a", s);
        same("outputs, pull-up", oa, want_a, 8);
        same("outputs, pull-up and pull-down", ob, want_b, 4);
    }
    // 6. combine_weights: MAME's order and rounding, any number of values
    {
        static const double w[5] = {0.25, 0.5, 1.0, 2.0, 4.0};
        CHECK(combine_weights(w, 1) == 0, "0.25: (int)0.75 is 0");
        CHECK(combine_weights(w, 0, 1) == 1 && combine_weights(w, 1, 1) == 1, "0.5 and 0.75 round to 1");
        CHECK(combine_weights(w, 1, 1, 1, 1, 1) == 8, "five values: (int)(7.75 + 0.5) is 8");
        CHECK(combine_weights(w, 0, 0, 3) == 3, "a value not a bit: (int)(3 x 1.0 + 0.5) is 3");
    }
    // 7. what MAME stops on (fatalerror, assert): 0 back, nothing written
    {
        static const int res[RESNET_MAX_RES + 1] = {1000};
        double w[RESNET_MAX_RES + 1];
        memset(w, 0x55, sizeof w);
        CHECK(compute_resistor_weights(0, 255, -1.0, 0, res, w, 0, 0, 0, res, w, 0, 0, 0, res, w, 0, 0) == 0,
              "no network taken");
        CHECK(compute_resistor_weights(0, 255, -1.0, RESNET_MAX_RES + 1, res, w, 0, 0, 0, NULL, NULL, 0, 0, 0, NULL, NULL,
                                       0, 0) == 0,
              "too many resistors taken");
        CHECK(compute_resistor_weights(255, 255, -1.0, 1, res, w, 0, 0, 0, NULL, NULL, 0, 0, 0, NULL, NULL, 0, 0) == 0,
              "minval == maxval taken");
        CHECK(compute_resistor_net_outputs(0, 255, -1.0, RESNET_MAX_RES + 1, res, w, 0, 0, 0, NULL, NULL, 0, 0, 0, NULL,
                                           NULL, 0, 0) == 0,
              "too many resistors taken (outputs)");
        int untouched = 1;
        for (int i = 0; i < RESNET_MAX_RES + 1; i++) {
            unsigned char x[sizeof(double)];
            memcpy(x, &w[i], sizeof x);
            for (unsigned k = 0; k < sizeof x; k++) untouched &= x[k] == 0x55;
        }
        CHECK(untouched, "a refused call wrote weights");
    }

    printf(fails ? "lib/resnet: %d FAILED\n" : "lib/resnet: ok\n", fails);
    return fails != 0;
}
