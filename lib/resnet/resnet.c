// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// resnet.c -- see resnet.h. MAME 0.288's src/emu/video/resnet.cpp
// (compute_resistor_weights, compute_resistor_net_outputs) and resnet.h
// (combine_weights) in C: the same sums in the same order, so the same
// doubles come out (README.md, "How it was checked").
#include "resnet.h"

typedef struct {
    int count, pd, pu;
    const int *res;
    double *out;
} net_t;

// the networks given (count > 0), in order; 0 if none, or one too big
static int take_nets(net_t *nets, int count_1, const int *r1, double *o1, int pd1, int pu1, int count_2,
                     const int *r2, double *o2, int pd2, int pu2, int count_3, const int *r3, double *o3, int pd3,
                     int pu3) {
    const net_t all[RESNET_MAX_NETS] = {{count_1, pd1, pu1, r1, o1}, {count_2, pd2, pu2, r2, o2}, {count_3, pd3, pu3, r3, o3}};
    int k = 0;
    for (int i = 0; i < RESNET_MAX_NETS; i++) {
        if (all[i].count > RESNET_MAX_RES) return 0;
        if (all[i].count > 0) nets[k++] = all[i];
    }
    return k;
}

static double clamp(double v, double lo, double hi) { return v < lo ? lo : hi < v ? hi : v; }

double compute_resistor_weights(int minval, int maxval, double scaler,
                                int count_1, const int *resistances_1, double *weights_1, int pulldown_1, int pullup_1,
                                int count_2, const int *resistances_2, double *weights_2, int pulldown_2, int pullup_2,
                                int count_3, const int *resistances_3, double *weights_3, int pulldown_3, int pullup_3) {
    net_t nets[RESNET_MAX_NETS];
    const int k = take_nets(nets, count_1, resistances_1, weights_1, pulldown_1, pullup_1, count_2, resistances_2,
                            weights_2, pulldown_2, pullup_2, count_3, resistances_3, weights_3, pulldown_3, pullup_3);
    if (!k || minval >= maxval) return 0;
    double w[RESNET_MAX_NETS][RESNET_MAX_RES], max_out[RESNET_MAX_NETS] = {0};
    for (int i = 0; i < k; i++)
        for (int n = 0; n < nets[i].count; n++) {
            // only resistor n driven high (to Vcc), the others and the
            // pulldown to ground, the pullup to Vcc
            double r0 = nets[i].pd == 0 ? 1.0 / 1e12 : 1.0 / nets[i].pd;
            double r1 = nets[i].pu == 0 ? 1.0 / 1e12 : 1.0 / nets[i].pu;
            for (int j = 0; j < nets[i].count; j++) {
                const double r = 1.0 * nets[i].res[j];
                if (r == 0.0) continue;
                if (j == n)
                    r1 += 1.0 / r;
                else
                    r0 += 1.0 / r;
            }
            r0 = 1.0 / r0;
            r1 = 1.0 / r1;
            const double vout = (maxval - minval) * r0 / (r1 + r0) + minval;
            w[i][n] = clamp(vout, (double)minval, (double)maxval);
        }
    // the network with the biggest total output (the first of a tie)
    int big = 0;
    double max = 0.0;
    for (int i = 0; i < k; i++) {
        double sum = 0.0;
        for (int n = 0; n < nets[i].count; n++) sum += w[i][n];
        max_out[i] = sum;
        if (max < sum) {
            max = sum;
            big = i;
        }
    }
    const double scale = scaler < 0.0 ? (double)maxval / max_out[big] : scaler;
    for (int i = 0; i < k; i++)
        for (int n = 0; n < nets[i].count; n++) nets[i].out[n] = w[i][n] * scale;
    return scale;
}

// network i's output for input value n: the resistors whose bit is 0 pull
// to ground
static double net_output(const net_t *net, int minval, int maxval, int n) {
    double r0 = net->pd == 0 ? 1.0 / 1e12 : 1.0 / net->pd;
    double r1 = net->pu == 0 ? 1.0 / 1e12 : 1.0 / net->pu;
    for (int j = 0; j < net->count; j++) {
        const double r = 1.0 * net->res[j];
        if ((n & (1 << j)) == 0 && r != 0.0) r0 += 1.0 / r;
    }
    r0 = 1.0 / r0;
    r1 = 1.0 / r1;
    const double vout = (maxval - minval) * r0 / (r1 + r0) + minval;
    return clamp(vout, (double)minval, (double)maxval);
}

double compute_resistor_net_outputs(int minval, int maxval, double scaler,
                                    int count_1, const int *resistances_1, double *outputs_1, int pulldown_1, int pullup_1,
                                    int count_2, const int *resistances_2, double *outputs_2, int pulldown_2, int pullup_2,
                                    int count_3, const int *resistances_3, double *outputs_3, int pulldown_3, int pullup_3) {
    net_t nets[RESNET_MAX_NETS];
    const int k = take_nets(nets, count_1, resistances_1, outputs_1, pulldown_1, pullup_1, count_2, resistances_2,
                            outputs_2, pulldown_2, pullup_2, count_3, resistances_3, outputs_3, pulldown_3, pullup_3);
    if (!k || minval >= maxval) return 0;
    // the lowest and highest output of all the networks (MAME keeps every
    // output in a table first; working each out twice gives the same doubles)
    double min = maxval, max = minval;
    for (int i = 0; i < k; i++) {
        double max_tmp = minval, min_tmp = maxval;
        for (int n = 0; n < (1 << nets[i].count); n++) {
            const double o = net_output(&nets[i], minval, maxval, n);
            if (min_tmp > o) min_tmp = o;
            if (max_tmp < o) max_tmp = o;
        }
        if (min > min_tmp) min = min_tmp;
        if (max < max_tmp) max = max_tmp;
    }
    const double scale = scaler < 0.0 ? (double)maxval / (max - min) : scaler;
    for (int i = 0; i < k; i++)
        for (int n = 0; n < (1 << nets[i].count); n++) nets[i].out[n] = (net_output(&nets[i], minval, maxval, n) - min) * scale;
    return scale;
}

int resnet_combine(const double *tab, int n, const int *w) {
    // MAME's (tab[0] * w0) + ((tab[1] * w1) + ... (tab[n - 1] * wn-1)): each
    // product on its own, so no compiler fuses one into a multiply-add
    double sum = 0.0;
    for (int i = n - 1; i >= 0; i--) {
        const double p = tab[i] * w[i];
        sum = i == n - 1 ? p : p + sum;
    }
    return (int)(sum + 0.5);
}
