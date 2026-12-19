// cvneed.c -- cvsd.h's cvsd_need() and cvsd_need_bad(): the files a plugin
// needs (cvplugin's NEEDS), as the menu found them (cvlaunch.h's needs
// block, firmware 1.11). A file of its own, beside cvsd.c, so the card's
// code is built as it was for plugins that need nothing.
//
// It runs a few times a start, so it is built small rather than fast: a
// plugin's code is in its RAM, and cvlaunch.h's bit-by-bit CRC inlined and
// unrolled at -O3 cost over 500 bytes in each function that checked or
// sealed the block. Here the CRC is one function (cvlaunch.h's CVL_CRC),
// and these functions and the header's checks are built for size.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
// (no strrchr or strncpy here, nor memchr or strlen in cvlaunch.h's checks:
// newlib's pull in over 300 bytes a plugin may not otherwise have)

#if defined(__GNUC__) && !defined(__clang__)
#define CVNEED_SMALL __attribute__((noinline, optimize("Os")))
#else
#define CVNEED_SMALL __attribute__((noinline))
#endif

CVNEED_SMALL static uint32_t cvneed_crc(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *b++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}
#define CVL_CRC cvneed_crc

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("Os")
#include "cvsd.h"
#pragma GCC pop_options
#else
#include "cvsd.h"
#endif

CVNEED_SMALL const char *cvsd_need(int k, fs_file_t *f) {
    const cvn_t *n = cvn_of(CVL_BLOCK, CVN_BLOCK);
    if (!n || k < 0 || k >= n->n) return NULL;
    const char *path = cvn_path(n, k);
    if (f) {
        memset(f, 0, sizeof *f);
        const char *name = path;           // the path's last part
        for (const char *s = path; *s; s++)
            if (*s == '/') name = s + 1;
        for (size_t i = 0; name[i] && i < sizeof f->name - 1; i++) f->name[i] = name[i];
        f->size = n->file_size[k];
        f->first_clus = n->file_clus[k];
        f->contig = n->contig[k];
    }
    return path;
}

CVNEED_SMALL void cvsd_need_bad(int k) {
    cvn_t *n = cvn_of(CVL_BLOCK, CVN_BLOCK);
    if (!n || k < 0 || k >= n->n) return;
    n->bad |= (uint8_t)(1u << k);
    cvn_seal(n);
}
