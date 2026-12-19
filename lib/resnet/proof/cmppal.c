// cmppal.c -- taitosj's pens from lib/resnet against MAME's own
// (paltap.lua's lines on stdin): taitosj_v.cpp's set_pens, with the
// weights and combine_weights from lib/resnet, for each palette RAM seen,
// pen for pen (prove.sh palette)
#include <stdio.h>
#include <string.h>

#include "resnet/resnet.h"

int main(void) {
    static const int resistances[3] = {1000, 470, 270};
    double rweights[3], gweights[3], bweights[3];
    compute_resistor_weights(0, 255, -1.0, 3, resistances, rweights, 0, 0, 3, resistances, gweights, 0, 0, 3,
                             resistances, bweights, 0, 0);
    static char text[1024];
    unsigned ram[128], frame;
    char pens[64 * 6 + 1], ramhex[257];
    int lines = 0, bad = 0, lit = 0, shown = 0, kinds = 0;
    static unsigned seen[64][64];       // the distinct palettes (up to 64)
    int level_seen[3][256] = {{0}};     // each channel's levels in MAME's pens
    while (fgets(text, sizeof text, stdin)) {
        if (sscanf(text, "P %u %256s %384s", &frame, ramhex, pens) != 3) continue;
        lines++;
        for (int i = 0; i < 128; i++) sscanf(ramhex + 2 * i, "%2x", &ram[i]);
        int wrong = 0, any = 0;
        unsigned rgb[64];
        for (int i = 0; i < 64; i++) {
            // set_pens, as taitosj_v.cpp has it
            int val = (int)ram[(i << 1) | 0x01];
            int bit0 = (~val >> 6) & 0x01;
            int bit1 = (~val >> 7) & 0x01;
            val = (int)ram[(i << 1) | 0x00];
            int bit2 = (~val >> 0) & 0x01;
            const int r = combine_weights(rweights, bit0, bit1, bit2);
            val = (int)ram[(i << 1) | 0x01];
            bit0 = (~val >> 3) & 0x01;
            bit1 = (~val >> 4) & 0x01;
            bit2 = (~val >> 5) & 0x01;
            const int g = combine_weights(gweights, bit0, bit1, bit2);
            bit0 = (~val >> 0) & 0x01;
            bit1 = (~val >> 1) & 0x01;
            bit2 = (~val >> 2) & 0x01;
            const int b = combine_weights(bweights, bit0, bit1, bit2);
            rgb[i] = (unsigned)(r << 16 | g << 8 | b);
            unsigned mame;
            sscanf(pens + 6 * i, "%6x", &mame);
            any |= mame != 0;
            level_seen[0][mame >> 16 & 255] = level_seen[1][mame >> 8 & 255] = level_seen[2][mame & 255] = 1;
            if (mame != rgb[i]) {
                wrong++;
                if (shown++ < 5) printf("frame %u pen %d: %06x, MAME's %06x\n", frame, i, rgb[i], mame);
            }
        }
        lit += any;
        bad += wrong != 0;
        int k = 0;
        while (k < kinds && memcmp(seen[k], rgb, sizeof rgb)) k++;
        if (k == kinds && kinds < 64) memcpy(seen[kinds++], rgb, sizeof rgb);
    }
    int levels[3] = {0, 0, 0};
    for (int c = 0; c < 3; c++)
        for (int v = 0; v < 256; v++) levels[c] += level_seen[c][v];
    printf("%d pictures (%d with a pen not black), %d palettes, %d with a pen that differs\n", lines, lit, kinds, bad);
    printf("levels seen: red %d, green %d, blue %d of 8\n", levels[0], levels[1], levels[2]);
    printf(lines && lit && !bad ? "cmppal: ok\n" : "cmppal: FAILED\n");
    return !(lines && lit && !bad);
}
