// cardcat.c -- a file read out of a card image, or a folder listed, with
// the cart's file system code (sdk/.../sdplayer/fsro.c): tools/cardcat.sh runs it.
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE             // pread, with Linux's C library
#endif
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fsro.h"

static int fd;

static bool rd(uint32_t lba, uint8_t *buf) { return pread(fd, buf, 512, (off_t)lba * 512) == 512; }

int main(int argc, char **argv) {
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "usage: tools/cardcat.sh IMAGE /PATH/ON/THE/CARD [OUT]   (a folder: its list)\n");
        return 2;
    }
    if ((fd = open(argv[1], O_RDONLY)) < 0) { perror(argv[1]); return 2; }
    static fs_t fs;
    fs_file_t e;
    int r = fs_mount(&fs, rd);
    if (r != FS_OK) { fprintf(stderr, "cardcat: %s: no FAT16, FAT32 or exFAT volume the cart can read (%d)\n", argv[1], r); return 1; }
    if ((r = fs_find(&fs, argv[2], &e)) != FS_OK) { fprintf(stderr, "cardcat: %s isn't on the card (%d)\n", argv[2], r); return 1; }
    FILE *out = argc == 4 ? fopen(argv[3], "wb") : stdout;
    if (!out) { perror(argv[3]); return 2; }
    if (e.is_dir) {                 // a line a file: its size (or "dir") and its full name
        static fs_dir_t d;
        if ((r = fs_dir_open(&fs, &d, &e)) != FS_OK) { fprintf(stderr, "cardcat: can't list %s (%d)\n", argv[2], r); return 1; }
        while ((r = fs_dir_next(&fs, &d, &e)) == 1) {
            if (e.is_dir) fprintf(out, "%12s  %s/\n", "dir", d.lname);
            else fprintf(out, "%12llu  %s\n", (unsigned long long)e.size, d.lname);
        }
        if (r < 0) { fprintf(stderr, "cardcat: listing %s failed (%d)\n", argv[2], r); return 1; }
    } else {
        if ((r = fs_open(&fs, &e)) != FS_OK) { fprintf(stderr, "cardcat: can't open %s (%d)\n", argv[2], r); return 1; }
        uint8_t sec[512];
        for (uint64_t at = 0; at < e.size; at += 512) {
            const uint32_t lba = fs_lba(&fs, (uint32_t)(at / 512));
            if (!lba || !rd(lba, sec)) { fprintf(stderr, "cardcat: %s: can't read past byte %llu\n", argv[2], (unsigned long long)at); return 1; }
            const size_t n = e.size - at < 512 ? (size_t)(e.size - at) : 512;
            if (fwrite(sec, 1, n, out) != n) { perror("cardcat"); return 2; }
        }
    }
    return fclose(out) ? 2 : 0;
}
