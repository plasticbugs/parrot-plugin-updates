// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// arcroms.c -- see arcroms.h. From the cart's Donkey Kong, Time Pilot and
// Mappy plugins (dkcard.c, tpcard.c, mpcard.c), which share it. The zip
// reading is the zip format's own (PKWARE's APPNOTE): the end record, the
// central directory, each entry's local header; deflate is the SDK's
// swzip_inflate.
#include "arcroms.h"

#include <string.h>

#include "swzip.h"

uint32_t arc_crc32(uint32_t crc, const void *data, uint32_t n) {
    static const uint32_t t[16] = {0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4,
                                   0x4db26158, 0x5005713c, 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
                                   0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
    const uint8_t *p = data;
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ t[crc & 15];
        crc = (crc >> 4) ^ t[crc & 15];
    }
    return ~crc;
}

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t le16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }

// which ROM still to find has this size and CRC-32 (-1: none)
static int wanted(const arc_rom_t *roms, int n, uint32_t size, uint32_t crc, uint32_t found) {
    for (int i = 0; i < n && i < ARC_ROMS_MAX; i++)
        if (roms[i].size == size && roms[i].crc == crc && !(found >> i & 1)) return i;
    return -1;
}

static bool size_ok(const arc_rom_t *roms, int n, uint32_t size) {
    for (int i = 0; i < n && i < ARC_ROMS_MAX; i++)
        if (roms[i].size == size) return true;
    return false;
}

static void put(const arc_rom_t *r, const uint8_t *data) { memmove(r->to, data, r->size); }

// A zip: its end record and directory (the last of the file), then every
// entry the directory says is a ROM still wanted, unpacked into buf and
// put in its place if its CRC-32 is right
static uint32_t take_zip(arc_read_fn read, void *ctx, uint32_t size, const arc_rom_t *roms, int n, uint32_t found,
                         uint8_t *buf, uint32_t max) {
    uint32_t tail = size < 1024 ? size : 1024, end;
    if (tail < 22 || tail > max || !read(ctx, size - tail, buf, tail)) return found;
    for (end = tail - 22;; end--) {
        if (le32(buf + end) == 0x06054B50) break;
        if (!end) return found;
    }
    const uint32_t count = le16(buf + end + 10), cd_size = le32(buf + end + 12), cd_at = le32(buf + end + 16);
    static struct { uint32_t local, csize; uint16_t method; int8_t rom; } want[ARC_ROMS_MAX];
    int k = 0;
    if (cd_size > max || cd_at > size || cd_size > size - cd_at || !read(ctx, cd_at, buf, cd_size)) return found;
    for (uint32_t at = 0, e_n = 0; e_n < count && at + 46 <= cd_size && k < ARC_ROMS_MAX; e_n++) {
        const uint8_t *e = buf + at;
        if (le32(e) != 0x02014B50) break;
        const int rom = wanted(roms, n, le32(e + 24), le32(e + 16), found);
        bool again = false;
        for (int j = 0; j < k; j++) again |= want[j].rom == rom;
        if (rom >= 0 && !again && ((le32(e + 20) + 3) & ~3u) + roms[rom].size <= max) {
            want[k].local = le32(e + 42);
            want[k].csize = le32(e + 20);
            want[k].method = (uint16_t)le16(e + 10);
            want[k++].rom = (int8_t)rom;
        }
        at += 46 + le16(e + 28) + le16(e + 30) + le16(e + 32);
    }
    for (int j = 0; j < k; j++) {
        static uint8_t head[30];
        const arc_rom_t *r = &roms[want[j].rom];
        if (want[j].local + 30 > size || !read(ctx, want[j].local, head, 30) || le32(head) != 0x04034B50) continue;
        const uint32_t data = want[j].local + 30 + le16(head + 26) + le16(head + 28);
        if (data + want[j].csize > size || !read(ctx, data, buf, want[j].csize)) continue;
        // unpacked after the packed bytes in buf (a stored one is there already)
        uint8_t *rom = buf + ((want[j].csize + 3) & ~3u);
        const bool ok = want[j].method == 8 ? swzip_inflate(buf, want[j].csize, rom, r->size)
                      : want[j].method == 0 && want[j].csize == r->size ? (rom = buf, true) : false;
        if (ok && arc_crc32(0, rom, r->size) == r->crc) {
            put(r, rom);
            found |= 1u << want[j].rom;
        }
    }
    return found;
}

// a file: a ROM by itself (read, known by its CRC-32, put in its place), or a zip of them
uint32_t arc_roms_take(arc_read_fn read, void *ctx, uint32_t size, const arc_rom_t *roms, int n, uint32_t found,
                       uint8_t *buf, uint32_t max) {
    if (size < 1 || size > 0x1000000) return found;
    if (size_ok(roms, n, size) && size <= max) {
        if (!read(ctx, 0, buf, size)) return found;
        const int rom = wanted(roms, n, size, arc_crc32(0, buf, size), found);
        if (rom >= 0) {
            put(&roms[rom], buf);
            return found | 1u << rom;
        }
        if (size < 22 || le32(buf) != 0x04034B50) return found;
    } else {
        uint8_t magic[4];
        if (size < 22 || !read(ctx, 0, magic, 4) || le32(magic) != 0x04034B50) return found;
    }
    return take_zip(read, ctx, size, roms, n, found, buf, max);
}

int arc_roms_missing(const arc_rom_t *roms, int n, uint32_t found, const char **first) {
    int missing = 0;
    if (first) *first = "";
    for (int i = 0; i < n && i < ARC_ROMS_MAX; i++)
        if (!(found >> i & 1) && !missing++ && first) *first = roms[i].name;
    return missing;
}

// ---- a scratch buffer, and a set in memory ----------------------------------------------
size_t arc_roms_place(arc_rom_t *roms, int n, uint8_t *scratch) {
    size_t at = 0;
    for (int i = 0; i < n && i < ARC_ROMS_MAX; i++) {
        roms[i].to = scratch + at;
        at += roms[i].size;
    }
    return at;
}

typedef struct {
    const uint8_t *p;
    uint32_t n;
} mem_ctx_t;

static bool mem_read(void *ctx, uint32_t pos, uint8_t *dst, uint32_t n) {
    const mem_ctx_t *m = ctx;
    if (pos > m->n || n > m->n - pos) return false;
    memmove(dst, m->p + pos, n);
    return true;
}

uint32_t arc_roms_take_mem(const uint8_t *file, uint32_t size, const arc_rom_t *roms, int n, uint32_t found,
                           uint8_t *buf, uint32_t max) {
    mem_ctx_t m = {file, size};
    return arc_roms_take(mem_read, &m, size, roms, n, found, buf, max);
}

// (the last end record whose directory, as it says, ends where it starts:
// a stray "PK\5\6" in the data or the padding isn't one)
uint32_t arc_zip_size(const uint8_t *buf, uint32_t max) {
    if (max < 22 || le32(buf) != 0x04034B50) return 0;
    for (uint32_t i = max - 22 + 1; i-- > 0;) {
        if (le32(buf + i) != 0x06054B50) continue;
        const uint32_t cd_size = le32(buf + i + 12), cd_at = le32(buf + i + 16), comment = le16(buf + i + 20);
        if (cd_at <= i && cd_size == i - cd_at && i + 22 + comment <= max) return i + 22 + comment;
    }
    return 0;
}

#ifndef ARC_ROMS_NO_CARD
// ---- from the card -------------------------------------------------------------------
typedef struct {
    fs_t *fs;
    void (*tick)(void);
} card_ctx_t;

static uint8_t sec[512];                // (not on the stack: a plugin's is small)

// The finding, run once a start: built small rather than fast (a plugin's
// code is in its RAM). The reading (card_read, arc_roms_take) stays fast.
#if defined(__GNUC__) && !defined(__clang__)
#define ARC_SMALL __attribute__((noinline, optimize("Os")))
#else
#define ARC_SMALL __attribute__((noinline))
#endif

// n bytes of the open file from pos
static bool card_read(void *p, uint32_t pos, uint8_t *dst, uint32_t n) {
    const card_ctx_t *c = p;
    while (n) {
        const uint32_t lba = fs_lba(c->fs, pos / 512), o = pos % 512, k = 512 - o < n ? 512 - o : n;
        if (!lba || !c->fs->read(lba, sec)) return false;
        memcpy(dst, sec + o, k);
        dst += k;
        pos += k;
        n -= k;
        if (c->tick) c->tick();
    }
    return true;
}

ARC_SMALL static uint32_t take_file(fs_t *fs, const fs_file_t *f, const arc_rom_t *roms, int n, uint32_t found, uint8_t *buf,
                          uint32_t max, void (*tick)(void)) {
    if (f->is_dir || f->size > 0x1000000 || fs_open(fs, f) != FS_OK) return found;
    card_ctx_t c = {fs, tick};
    return arc_roms_take(card_read, &c, (uint32_t)f->size, roms, n, found, buf, max);
}

static fs_dir_t dir;                    // (too big for the stack)

// every file in the folder home but the one whose first cluster is skip (0: none)
// (each file as the listing comes to it: a listing keeps its place through
// a file's reads, fsro.h; fs_dir_next gives 1 for each entry)
ARC_SMALL static uint32_t take_folder(fs_t *fs, const char *home, uint32_t skip, const arc_rom_t *roms, int n, uint32_t found,
                            uint8_t *buf, uint32_t max, void (*tick)(void)) {
    const uint32_t all = ARC_ROMS_ALL(n > ARC_ROMS_MAX ? ARC_ROMS_MAX : n);
    fs_file_t e;
    if (found != all && home && fs_dir_open_path(fs, &dir, home) == FS_OK)
        while (found != all && fs_dir_next(fs, &dir, &e) == 1)
            if (!skip || e.first_clus != skip) found = take_file(fs, &e, roms, n, found, buf, max, tick);
    return found;
}

ARC_SMALL uint32_t arc_roms_load(fs_t *fs, const char *home, const char *zip, const arc_rom_t *roms, int n, uint8_t *buf,
                       uint32_t max, void (*tick)(void)) {
    const uint32_t all = ARC_ROMS_ALL(n > ARC_ROMS_MAX ? ARC_ROMS_MAX : n);
    uint32_t found = take_folder(fs, home, 0, roms, n, 0, buf, max, tick);
    fs_file_t e;
    if (zip && found != all && fs_find(fs, zip, &e) == FS_OK) found = take_file(fs, &e, roms, n, found, buf, max, tick);
    return found;
}

// path's file f, then the rest of its folder. The folder's path is put in
// sec, which take_folder needs only until the folder is open (sec is then
// card_read's again).
ARC_SMALL static uint32_t take_here(fs_t *fs, const char *path, const fs_file_t *f, const arc_rom_t *roms, int n,
                                    uint32_t found, uint8_t *buf, uint32_t max, void (*tick)(void)) {
    found = take_file(fs, f, roms, n, found, buf, max, tick);
    size_t len = 0, slash = 0;             // (strrchr would bring in newlib's strchr)
    for (; path[len]; len++)
        if (path[len] == '/') slash = len + 1;
    if (!slash || slash > sizeof sec) return found;
    memcpy(sec, path, slash - 1);
    sec[slash - 1] = 0;
    return take_folder(fs, slash > 1 ? (const char *)sec : "/", f->first_clus, roms, n, found, buf, max, tick);
}

ARC_SMALL uint32_t arc_roms_need(fs_t *fs, int k, const char *dflt, const char *home, const char *zip, const arc_rom_t *roms, int n,
                       uint8_t *buf, uint32_t max, void (*tick)(void), bool *menu) {
    const uint32_t all = ARC_ROMS_ALL(n > ARC_ROMS_MAX ? ARC_ROMS_MAX : n);
    fs_file_t f;
    const char *path = cvsd_need(k, &f);
    if (menu) *menu = path != NULL;
    if (path) return take_here(fs, path, &f, roms, n, 0, buf, max, tick);
    uint32_t found = 0;
    if (dflt && fs_find(fs, dflt, &f) == FS_OK && !f.is_dir) found = take_here(fs, dflt, &f, roms, n, found, buf, max, tick);
    if (found != all) found = take_folder(fs, home, 0, roms, n, found, buf, max, tick);
    if (zip && found != all && fs_find(fs, zip, &f) == FS_OK) found = take_file(fs, &f, roms, n, found, buf, max, tick);
    return found;
}
#endif
