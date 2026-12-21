// qr.c -- see qr.h. Written for Online Updater from the standard
// (ISO/IEC 18004): byte mode, level M, versions 1 to 6. Small on purpose:
// one block size per version (true of level M up to version 6), and no
// version information (version 7 and up).
// SPDX-License-Identifier: MIT
#include "qr.h"

#include <string.h>

#define DARK 1
#define FUNC 2                          // a function module: finders, timing, format...

//                                v1  v2  v3  v4  v5   v6
static const uint8_t DATA[6]   = {16, 28, 44, 64, 86, 108};    // data codewords, level M
static const uint8_t ECC[6]    = {10, 16, 26, 18, 24, 16};     // error correction codewords a block
static const uint8_t BLOCKS[6] = {1, 1, 1, 2, 2, 4};

static qr_t *q;
static int sz;

static void put(int x, int y, bool dark, bool func) {
    q->m[y * QR_MAX + x] = (uint8_t)((dark ? DARK : 0) | (func ? FUNC : 0));
}
static bool is_func(int x, int y) { return q->m[y * QR_MAX + x] & FUNC; }

// ---- Reed-Solomon over GF(256), x^8 + x^4 + x^3 + x^2 + 1 -------------------------------
static uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = (uint8_t)((a << 1) ^ (a & 0x80 ? 0x1D : 0));
        b >>= 1;
    }
    return r;
}

// the n error correction codewords of data[0..len)
static void rs(const uint8_t *data, int len, uint8_t *out, int n) {
    uint8_t gen[32];                    // the generator, its leading 1 left out
    memset(gen, 0, sizeof gen);
    gen[n - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < n; i++) {       // times (x - root), root = 2^i
        for (int j = 0; j < n; j++) {
            gen[j] = gmul(gen[j], root);
            if (j + 1 < n) gen[j] ^= gen[j + 1];
        }
        root = gmul(root, 2);
    }
    memset(out, 0, (size_t)n);
    for (int i = 0; i < len; i++) {
        const uint8_t f = data[i] ^ out[0];
        memmove(out, out + 1, (size_t)(n - 1));
        out[n - 1] = 0;
        for (int j = 0; j < n; j++) out[j] ^= gmul(gen[j], f);
    }
}

// ---- the fixed patterns ----------------------------------------------------------------------
static void finder(int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++)
        for (int dx = -4; dx <= 4; dx++) {
            const int x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= sz || y >= sz) continue;
            const int d = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
            put(x, y, d != 2 && d != 4, true);
        }
}

static void format_bits(int mask) {
    const int data = (0 << 3) | mask;   // level M is 00
    int rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    const int bits = ((data << 10) | rem) ^ 0x5412;
#define BIT(i) (((bits >> (i)) & 1) != 0)
    for (int i = 0; i <= 5; i++) put(8, i, BIT(i), true);
    put(8, 7, BIT(6), true);
    put(8, 8, BIT(7), true);
    put(7, 8, BIT(8), true);
    for (int i = 9; i < 15; i++) put(14 - i, 8, BIT(i), true);
    for (int i = 0; i < 8; i++) put(sz - 1 - i, 8, BIT(i), true);
    for (int i = 8; i < 15; i++) put(8, sz - 15 + i, BIT(i), true);
#undef BIT
    put(8, sz - 8, true, true);         // the dark module
}

static void patterns(int version) {
    for (int i = 0; i < sz; i++) {     // timing
        put(6, i, i % 2 == 0, true);
        put(i, 6, i % 2 == 0, true);
    }
    finder(3, 3);
    finder(sz - 4, 3);
    finder(3, sz - 4);
    if (version >= 2) {                 // one alignment pattern up to version 6
        const int c = sz - 7;
        for (int dy = -2; dy <= 2; dy++)
            for (int dx = -2; dx <= 2; dx++) {
                const int d = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
                put(c + dx, c + dy, d != 1, true);
            }
    }
    format_bits(0);                     // (reserves its modules; drawn again with the mask)
}

// ---- the data's modules ----------------------------------------------------------------------
static void place(const uint8_t *cw, int n) {
    int i = 0;
    for (int right = sz - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;      // (the timing column)
        for (int v = 0; v < sz; v++)
            for (int j = 0; j < 2; j++) {
                const int x = right - j;
                const bool up = ((right + 1) & 2) == 0;
                const int y = up ? sz - 1 - v : v;
                if (is_func(x, y)) continue;
                const bool dark = i < n * 8 && ((cw[i >> 3] >> (7 - (i & 7))) & 1);
                put(x, y, dark, false);
                i++;
            }
    }
}

static bool masked(int mask, int x, int y) {
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static void apply_mask(int mask) {
    for (int y = 0; y < sz; y++)
        for (int x = 0; x < sz; x++)
            if (!is_func(x, y) && masked(mask, x, y)) q->m[y * QR_MAX + x] ^= DARK;
}

// ---- the penalty rules, to pick the mask -----------------------------------------------------
static bool at(int x, int y, bool col) { return col ? qr_dark(q, y, x) : qr_dark(q, x, y); }

static long penalty(void) {
    long p = 0;
    int dark = 0;
    for (int pass = 0; pass < 2; pass++) {     // rows, then columns
        const bool col = pass;
        for (int y = 0; y < sz; y++) {
            int run = 1;
            for (int x = 1; x <= sz; x++) {    // rule 1: five or more the same in a line
                if (x < sz && at(x, y, col) == at(x - 1, y, col)) {
                    run++;
                    continue;
                }
                if (run >= 5) p += 3 + (run - 5);
                run = 1;
            }
            for (int x = 0; x + 11 <= sz; x++) {    // rule 3: 1:1:3:1:1 with four light beside it
                static const uint8_t pat[11] = {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0};
                bool a = true, b = true;
                for (int k = 0; k < 11; k++) {
                    a &= at(x + k, y, col) == pat[k];
                    b &= at(x + k, y, col) == pat[10 - k];
                }
                p += 40 * (a + b);
            }
        }
    }
    for (int y = 0; y < sz; y++)
        for (int x = 0; x < sz; x++) {
            dark += qr_dark(q, x, y);
            if (x + 1 < sz && y + 1 < sz) {     // rule 2: 2x2 blocks of one colour
                const bool c = qr_dark(q, x, y);
                if (qr_dark(q, x + 1, y) == c && qr_dark(q, x, y + 1) == c && qr_dark(q, x + 1, y + 1) == c) p += 3;
            }
        }
    const int total = sz * sz;                  // rule 4: dark modules away from half, in 5% steps
    const int off = dark * 20 - total * 10;
    const int k = ((off < 0 ? -off : off) + total - 1) / total - 1;
    return p + 10L * k;
}

// ---- the code ----------------------------------------------------------------------------------
bool qr_make(qr_t *out, const uint8_t *s, int n) {
    int v = 0;
    while (v < 6 && n > DATA[v] - 2) v++;
    out->size = 0;
    if (v == 6 || n < 0) return false;
    q = out;
    sz = 17 + 4 * (v + 1);
    // the bits: byte mode, the count, the bytes, the end, then the pad bytes
    static uint8_t data[108], cw[172], ecc[26];
    const int nd = DATA[v];
    memset(data, 0, sizeof data);
    data[0] = (uint8_t)(0x40 | (n >> 4));
    data[1] = (uint8_t)(n << 4);
    for (int i = 0; i < n; i++) {
        data[1 + i] |= (uint8_t)(s[i] >> 4);
        data[2 + i] = (uint8_t)(s[i] << 4);
    }
    for (int i = n + 2, k = 0; i < nd; i++, k++) data[i] = k % 2 ? 0x11 : 0xEC;
    // the blocks, interleaved: their data, then their error correction
    const int nb = BLOCKS[v], per = nd / nb, ne = ECC[v];
    int k = 0;
    for (int i = 0; i < per; i++)
        for (int b = 0; b < nb; b++) cw[k++] = data[b * per + i];
    for (int b = 0; b < nb; b++) {
        rs(data + b * per, per, ecc, ne);
        for (int i = 0; i < ne; i++) cw[nd + i * nb + b] = ecc[i];
    }
    k = nd + ne * nb;
    memset(q->m, 0, sizeof q->m);
    q->size = (uint8_t)sz;
    patterns(v + 1);
    place(cw, k);
    int best = 0;
    long best_p = -1;
    for (int mask = 0; mask < 8; mask++) {
        apply_mask(mask);
        format_bits(mask);
        const long p = penalty();
        if (best_p < 0 || p < best_p) best_p = p, best = mask;
        apply_mask(mask);               // (undone)
    }
    apply_mask(best);
    format_bits(best);
    return true;
}

int qr_wifi_text(char *out, int max, const char *ssid, const char *password) {
    int n = 0;
    const char *parts[5] = {"WIFI:T:WPA;S:", ssid, ";P:", password, ";;"};
    for (int p = 0; p < 5; p++)
        for (const char *c = parts[p]; *c; c++) {
            const bool esc = (p == 1 || p == 3) && strchr("\\;,:\"", *c);
            if (n + esc + 1 >= max) return -1;
            if (esc) out[n++] = '\\';
            out[n++] = *c;
        }
    out[n] = 0;
    return n;
}
