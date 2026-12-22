// test/uf2/uf2_test.c -- src/uf2pick.c: which blocks of a UF2 go to a Pico 2's
// bootloader. The firmware's own blocks go; the Pico SDK's RP2350-E10
// absolute block (which an A2 chip's bootrom writes at 0x10FFFF00, the
// last 4 KB of a 4 MB flash, where Parrot Wi-Fi keeps the saved network)
// and anything else don't. Then pico/PARROTWIFI.UF2 itself, as the app
// sends it.
//
//   uf2_test [UF2 ...]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uf2pick.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void block(uint8_t *b, uint32_t flags, uint32_t addr, uint32_t no, uint32_t total, uint32_t family) {
    memset(b, 0, 512);
    put32(b, 0x0A324655u), put32(b + 4, 0x9E5D5157u), put32(b + 508, 0x0AB16F30u);
    put32(b + 8, flags), put32(b + 12, addr), put32(b + 16, 256), put32(b + 20, no), put32(b + 24, total), put32(b + 28, family);
}

// picotool's: absolute family, block 0 of 2, 0xEF bytes, RP2_IGNORE_BLOCK
static void e10_block(uint8_t *b) {
    block(b, 0x2000 | 0x8000, 0x10FFFF00u, 0, 2, 0xE48BFF57u);
    memset(b + 32, 0xEF, 256);
    put32(b + 32 + 256, 0x9957E304u);
}

// the blocks of a file to send, as Online Updater counts them
static int sent(const uint8_t *f, int n, uf2_set_t *set, int *bad) {
    uf2_set_start(set);
    *bad = 0;
    for (int k = 0; k < n; k++) {
        const int p = uf2_pick(f + 512 * k);
        if (p == UF2_SEND) uf2_set_add(set, f + 512 * k);
        if (p == UF2_BAD) (*bad)++;
    }
    return (int)set->n;
}

static void made(void) {
    static uint8_t f[8 * 512];
    uf2_set_t set;
    int bad;
    // the E10 block first, then the image: the image goes, whole
    e10_block(f);
    for (int k = 0; k < 4; k++) block(f + 512 * (1 + k), 0x2000, 0x10000000u + 256u * k, (uint32_t)k, 4, 0xE48BFF59u);
    CHECK(uf2_pick(f) == UF2_SKIP, "the E10 absolute block isn't left out");
    CHECK(sent(f, 5, &set, &bad) == 4 && uf2_set_whole(&set) && !bad, "an image after the E10 block isn't whole");
    // the absolute family with no extension, anywhere: left out
    block(f, 0x2000, 0x10000000u, 0, 1, 0xE48BFF57u);
    CHECK(uf2_pick(f) == UF2_SKIP, "an absolute block isn't left out");
    // other families: RISC-V, Arm Non-secure, data, an RP2040's
    static const uint32_t others[] = {0xE48BFF5Au, 0xE48BFF5Bu, 0xE48BFF58u, 0xE48BFF56u};
    for (int i = 0; i < 4; i++) {
        block(f, 0x2000, 0x10000000u, 0, 1, others[i]);
        CHECK(uf2_pick(f) == UF2_SKIP, "family 0x%08x isn't left out", others[i]);
    }
    // no family, or "not main flash"
    block(f, 0, 0x10000000u, 0, 1, 0xE48BFF59u);
    CHECK(uf2_pick(f) == UF2_SKIP, "a block with no family isn't left out");
    block(f, 0x2001, 0x10000000u, 0, 1, 0xE48BFF59u);
    CHECK(uf2_pick(f) == UF2_SKIP, "a not-main-flash block isn't left out");
    // the saved network's sector, past the 4 MB, below the flash, and a block running into it
    static const uint32_t outside[] = {0x103FF000u, 0x103FFF00u, 0x10400000u, 0x10FFFF00u, 0x0FFFFF00u, 0x20000000u};
    for (int i = 0; i < 6; i++) {
        block(f, 0x2000, outside[i], 0, 1, 0xE48BFF59u);
        CHECK(uf2_pick(f) == UF2_SKIP, "a block for 0x%08x isn't left out", outside[i]);
    }
    block(f, 0x2000, 0x103FEF80u, 0, 1, 0xE48BFF59u);   // (256 bytes from 0x103FEF80 reach 0x103FF07F)
    CHECK(uf2_pick(f) == UF2_SKIP, "a block reaching into the saved network's sector isn't left out");
    block(f, 0x2000, 0x103FEF00u, 0, 1, 0xE48BFF59u);
    CHECK(uf2_pick(f) == UF2_SEND, "the last block below the saved network's sector is left out");
    // an image block left out leaves a gap: not whole, so nothing is written
    for (int k = 0; k < 4; k++) block(f + 512 * k, 0x2000, 0x103FE800u + 0x400u * k, (uint32_t)k, 4, 0xE48BFF59u);
    CHECK(sent(f, 4, &set, &bad) == 2 && !uf2_set_whole(&set), "an image with blocks in the saved network's sector counts as whole");
    // out of order, a short count, a wrong total
    for (int k = 0; k < 3; k++) block(f + 512 * k, 0x2000, 0x10000000u + 256u * k, (uint32_t)(2 - k), 3, 0xE48BFF59u);
    CHECK(sent(f, 3, &set, &bad) == 3 && !uf2_set_whole(&set), "blocks out of order count as whole");
    for (int k = 0; k < 3; k++) block(f + 512 * k, 0x2000, 0x10000000u + 256u * k, (uint32_t)k, 4, 0xE48BFF59u);
    CHECK(sent(f, 3, &set, &bad) == 3 && !uf2_set_whole(&set), "3 blocks of 4 count as whole");
    for (int k = 0; k < 3; k++) block(f + 512 * k, 0x2000, 0x10000000u + 256u * k, (uint32_t)k, k == 2 ? 4 : 3, 0xE48BFF59u);
    CHECK(sent(f, 3, &set, &bad) == 3 && !uf2_set_whole(&set), "blocks with two totals count as whole");
    // not a UF2 block at all
    memset(f, 0, 512);
    CHECK(uf2_pick(f) == UF2_BAD, "zeros are a UF2 block");
    block(f, 0x2000, 0x10000000u, 0, 1, 0xE48BFF59u);
    put32(f + 16, 477);
    CHECK(uf2_pick(f) == UF2_BAD, "a payload of 477 bytes is a UF2 block");
    block(f, 0x2000, 0x10000000u, 1, 1, 0xE48BFF59u);
    CHECK(uf2_pick(f) == UF2_BAD, "block 1 of 1 is a UF2 block");
    printf("made-up blocks: %s\n", fails ? "FAILED" : "all as they should be");
}

static void file(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) { printf("  FAIL: can't open %s\n", path); fails++; return; }
    fseek(fp, 0, SEEK_END);
    const long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t *f = malloc((size_t)size);
    if (!f || fread(f, 1, (size_t)size, fp) != (size_t)size || size % 512) { printf("  FAIL: %s: can't read it whole\n", path); fails++; fclose(fp); free(f); return; }
    fclose(fp);
    const int n = (int)(size / 512);
    uf2_set_t set;
    int bad;
    const int k = sent(f, n, &set, &bad);
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (int i = 0; i < n; i++)
        if (uf2_pick(f + 512 * i) == UF2_SEND) {
            const uint32_t a = get32(f + 512 * i + 12);
            if (a < lo) lo = a;
            if (a + 256 > hi) hi = a + 256;
        }
    printf("%s: %d blocks, %d sent (0x%08x-0x%08x), %d left out%s\n", path, n, k, lo, hi, n - k - bad,
           uf2_set_whole(&set) ? ", a whole image" : "");
    CHECK(!bad && uf2_set_whole(&set) && hi <= UF2_KEEP, "%s: not a whole image below 0x%08x", path, UF2_KEEP);
    free(f);
}

int main(int argc, char **argv) {
    made();
    for (int i = 1; i < argc; i++) file(argv[i]);
    printf(fails ? "uf2_test: %d FAILED\n" : "uf2_test: all passed\n", fails);
    return fails ? 1 : 0;
}
