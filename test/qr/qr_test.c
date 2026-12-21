// test/qr/qr_test.c -- src/qr.c on this computer: each line of the input
// file is made into a QR code, written as a PNG (4 pixels a module, a
// quiet zone of 4) for test/qr/decode.swift to read back.
//   qr_test LINES OUT_DIR    -> OUT_DIR/N.png, and "N version" lines
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "qr.h"

static void be32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)(v >> 24), b[1] = (uint8_t)(v >> 16), b[2] = (uint8_t)(v >> 8), b[3] = (uint8_t)v; }

static void chunk(FILE *f, const char *type, const uint8_t *d, uint32_t n) {
    uint8_t h[8];
    be32(h, n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n) fwrite(d, 1, n, f);
    uLong c = crc32(0, (const Bytef *)type, 4);
    c = crc32(c, d, n);
    be32(h, (uint32_t)c);
    fwrite(h, 1, 4, f);
}

static int png(const char *path, const qr_t *q) {
    const int S = 4, Z = 4, w = (q->size + 2 * Z) * S;
    static uint8_t raw[(41 + 8) * 4 * ((41 + 8) * 4 + 1)], z[200000];
    for (int y = 0; y < w; y++) {
        raw[y * (w + 1)] = 0;
        for (int x = 0; x < w; x++) {
            const int mx = x / S - Z, my = y / S - Z;
            const int dark = mx >= 0 && my >= 0 && mx < q->size && my < q->size && qr_dark(q, mx, my);
            raw[y * (w + 1) + 1 + x] = dark ? 0 : 255;
        }
    }
    uLongf zn = sizeof z;
    if (compress(z, &zn, raw, (uLong)(w * (w + 1))) != Z_OK) return 1;
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ih[13];
    be32(ih, (uint32_t)w), be32(ih + 4, (uint32_t)w);
    ih[8] = 8, ih[9] = 0, ih[10] = 0, ih[11] = 0, ih[12] = 0;
    chunk(f, "IHDR", ih, 13);
    chunk(f, "IDAT", z, (uint32_t)zn);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: qr_test LINES OUT_DIR\n"); return 2; }
    FILE *in = fopen(argv[1], "r");
    if (!in) { perror(argv[1]); return 2; }
    char line[256], path[1024];
    static qr_t q;
    int n = 0, bad = 0;
    while (fgets(line, sizeof line, in)) {
        line[strcspn(line, "\n")] = 0;
        n++;
        if (!qr_make(&q, (const uint8_t *)line, (int)strlen(line))) {
            printf("%d too long\n", n);
            continue;
        }
        snprintf(path, sizeof path, "%s/%d.png", argv[2], n);
        bad |= png(path, &q);
        printf("%d version %d\n", n, (q.size - 17) / 4);
    }
    // a WIFI: text, escaped
    char w[96];
    const int k = qr_wifi_text(w, sizeof w, "Cafe;Net", "a:b\\c");
    if (k < 0 || strcmp(w, "WIFI:T:WPA;S:Cafe\\;Net;P:a\\:b\\\\c;;")) { printf("FAIL qr_wifi_text: %s\n", w); bad = 1; }
    if (qr_wifi_text(w, 20, "ParrotCart-AB12", "abcdefgh") != -1) { printf("FAIL qr_wifi_text: too long fits\n"); bad = 1; }
    return bad;
}
