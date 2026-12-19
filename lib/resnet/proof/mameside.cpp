// mameside.cpp -- MAME 0.288's own compute_resistor_weights,
// compute_resistor_net_outputs and combine_weights, built from $MAME_SRC
// (src/emu/video/resnet.cpp and resnet.h) with stub/emu.h, under C names
// for cmpnet.c (prove.sh)
#include "emu.h"
#include "video/resnet.h"

#define NETS(c, r, o, pd, pu) int c##_1, const int *r##_1, double *o##_1, int pd##_1, int pu##_1, \
    int c##_2, const int *r##_2, double *o##_2, int pd##_2, int pu##_2, \
    int c##_3, const int *r##_3, double *o##_3, int pd##_3, int pu##_3
#define ARGS(c, r, o, pd, pu) c##_1, r##_1, o##_1, pd##_1, pu##_1, c##_2, r##_2, o##_2, pd##_2, pu##_2, \
    c##_3, r##_3, o##_3, pd##_3, pu##_3

extern "C" double mame_weights(int minval, int maxval, double scaler, NETS(c, r, o, pd, pu)) {
    return compute_resistor_weights(minval, maxval, scaler, ARGS(c, r, o, pd, pu));
}

extern "C" double mame_outputs(int minval, int maxval, double scaler, NETS(c, r, o, pd, pu)) {
    return compute_resistor_net_outputs(minval, maxval, scaler, ARGS(c, r, o, pd, pu));
}

// combine_weights(tab, w[0], ..., w[n - 1]) for n = 1 to 8
extern "C" int mame_combine(const double *t, int n, const int *w) {
    double t1[1], t2[2], t3[3], t4[4], t5[5], t6[6], t7[7], t8[8];
    double *tabs[8] = {t1, t2, t3, t4, t5, t6, t7, t8};
    for (int i = 0; i < n; i++) tabs[n - 1][i] = t[i];
    switch (n) {
    case 1: return combine_weights(t1, w[0]);
    case 2: return combine_weights(t2, w[0], w[1]);
    case 3: return combine_weights(t3, w[0], w[1], w[2]);
    case 4: return combine_weights(t4, w[0], w[1], w[2], w[3]);
    case 5: return combine_weights(t5, w[0], w[1], w[2], w[3], w[4]);
    case 6: return combine_weights(t6, w[0], w[1], w[2], w[3], w[4], w[5]);
    case 7: return combine_weights(t7, w[0], w[1], w[2], w[3], w[4], w[5], w[6]);
    default: return combine_weights(t8, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    }
}
