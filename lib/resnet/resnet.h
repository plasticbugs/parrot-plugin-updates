// license:BSD-3-Clause
// copyright-holders:Couriersud
//
// resnet.h -- a board's colours from its resistor networks, as MAME 0.288
// works them out (src/emu/video/resnet.cpp and resnet.h): each colour bit
// drives a resistor into the monitor's input, and the level is what the
// network's conductances give. In C, for the cart. README.md has how it
// was checked against MAME.
//
// The same names and arguments as MAME's, so a driver's palette code
// ports as it is:
//
//   static const int resistances[3] = {1000, 470, 270};
//   double rweights[3], gweights[3], bweights[3];
//   compute_resistor_weights(0, 255, -1.0,
//           3, resistances, rweights, 0, 0,
//           3, resistances, gweights, 0, 0,
//           3, resistances, bweights, 0, 0);
//   int r = combine_weights(rweights, bit0, bit1, bit2);
//
// combine_weights() is MAME's template as a macro: the weights, then one
// value for each (usually a bit, 0 or 1), summed in MAME's order and
// rounded as MAME's int() of the sum + 0.5.
//
// compute_res_net() and compute_res_net_all() (the res_net_info form, with
// its amplifier and monitor models) are not here.
#pragma once

#define RESNET_MAX_NETS 3               // MAME's MAX_NETS
#define RESNET_MAX_RES 18               // MAME's MAX_RES_PER_NET

// Up to three networks at once (a count of 0 leaves one out). Each
// resistor's weight is the output with only it driven high, scaled so the
// network with the biggest total comes to maxval (scaler < 0), or by
// scaler. pulldown and pullup: a resistor to ground or to the supply, 0
// for none. Returns the scaler used. 0 (and nothing written) if no network
// is given or one has more than RESNET_MAX_RES resistors, where MAME stops
// with an error.
double compute_resistor_weights(int minval, int maxval, double scaler,
                                int count_1, const int *resistances_1, double *weights_1, int pulldown_1, int pullup_1,
                                int count_2, const int *resistances_2, double *weights_2, int pulldown_2, int pullup_2,
                                int count_3, const int *resistances_3, double *weights_3, int pulldown_3, int pullup_3);

// For open-collector PROM outputs: each network's output for every input
// value (1 << count of them into outputs_x), scaled from the lowest output
// of all networks to maxval. Returns the scaler used, or 0 as above. MAME
// keeps 6 MB of doubles for this; here it's done in two passes with none.
double compute_resistor_net_outputs(int minval, int maxval, double scaler,
                                    int count_1, const int *resistances_1, double *outputs_1, int pulldown_1, int pullup_1,
                                    int count_2, const int *resistances_2, double *outputs_2, int pulldown_2, int pullup_2,
                                    int count_3, const int *resistances_3, double *outputs_3, int pulldown_3, int pullup_3);

// tab[0] * w[0] + ... + tab[n - 1] * w[n - 1], added from the last as
// MAME's template does, + 0.5, then as an int
int resnet_combine(const double *tab, int n, const int *w);
#define combine_weights(tab, ...) \
    resnet_combine((tab), (int)(sizeof((int[]){__VA_ARGS__}) / sizeof(int)), (int[]){__VA_ARGS__})
