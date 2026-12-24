// card.c -- see card.h.
// SPDX-License-Identifier: MIT
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wrestrict"     // a folder's name from its parent's: both in card_dirs[], never the same one
#endif
#include "card.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "sha256.h"

fs_t card_fs;                           // the card, with writes
static fs_t src_fs;                     // the card again, read-only: a second open file (a copy's source)
char card_dirs[DIRS_MAX][DIR_LEN];
int card_ndirs;
card_plugin_t card_plugins[CARD_MAX];
int card_n;
bool card_more;
char card_firmware[17];

static uint8_t sec[512];

// ---- names -----------------------------------------------------------------------------
static int name16(const char *s, uint16_t *out, int max) {
    int n = 0;
    for (; s[n] && n < max; n++) out[n] = (uint8_t)s[n];
    return n;
}

static bool ends_with(const char *s, const char *tail) {
    const size_t a = strlen(s), b = strlen(tail);
    if (a < b) return false;
    for (size_t i = 0; i < b; i++) {
        char x = s[a - b + i], y = tail[i];
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
    }
    return true;
}

static bool same(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
        if (!x) return true;
    }
}

static void join(char *out, int max, const char *dir, const char *name) {
    snprintf(out, (size_t)max, "%s/%s", strcmp(dir, "/") ? dir : "", name);
}

// SMS.CVP -> SMS-NEW.CVP
static void tmp_name(const char *name, char *out, int max) {
    const size_t n = strlen(name);
    snprintf(out, (size_t)max, "%.*s-NEW.CVP", (int)(n >= 4 ? n - 4 : n), name);
}

// ---- the card ---------------------------------------------------------------------------
const char *card_mount(void) {
    if (!cvsd_card_in()) return "There's no SD card in the cart.";
    if (!cvsd_init()) return "The SD card didn't start.";
    if (fs_mount(&card_fs, cvsd_read) != FS_OK) return "We can't read this SD card. It needs to be FAT32 or exFAT.";
    fs_set_writer(&card_fs, cvsd_write);
    return NULL;
}

// ---- a plugin's header (card.js parse) ---------------------------------------------------
static uint32_t u32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

static void text(const uint8_t *b, int n, char *out) {
    int i = 0;
    for (; i < n && b[i]; i++) out[i] = b[i] >= 32 && b[i] <= 126 ? (char)b[i] : '?';
    out[i] = 0;
}

static bool id_ok(const char *s) {
    const char *dot = strchr(s, '.');
    if (!dot || dot == s || !dot[1]) return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '.' || *s == '-' || *s == '_')) return false;
    return true;
}

void cvp_parse(const uint8_t *b, uint32_t size, cvp_t *h) {
    static const uint8_t magic[8] = {'C', 'V', 'P', 'L', 'U', 'G', 0, 0};
    memset(h, 0, sizeof *h);
    if (size < 280) { h->code = CVP_ESIZE; return; }
    if (memcmp(b, magic, 8)) { h->code = CVP_EMAGIC; return; }
    const uint32_t hdr_size = u32(b + 8), image_size = u32(b + 16);
    memcpy(h->sha256, b + 20, 32);
    text(b + 52, 32, h->id);
    text(b + 84, 32, h->name);
    text(b + 116, 16, h->version);
    if (!h->name[0]) memcpy(h->name, h->id, sizeof h->name);
    if (!h->version[0]) strcpy(h->version, "?");
    if (hdr_size < 280 || (uint64_t)hdr_size + image_size > size) { h->code = CVP_ESIZE; return; }
    if (!id_ok(h->id)) { h->code = CVP_EID; return; }
    h->code = CVP_OK;
}

// the first three numbers, as digit strings without leading zeros
static void nums(const char *s, const char *part[3], int len[3]) {
    for (int k = 0; k < 3; k++) {
        const char *from = s;
        while (*s >= '0' && *s <= '9') s++;
        while (from < s && *from == '0') from++;
        part[k] = from;
        len[k] = (int)(s - from);
        if (*s == '.') s++;
    }
}

int vercmp(const char *a, const char *b) {
    const char *x[3], *y[3];
    int lx[3], ly[3];
    nums(a, x, lx);
    nums(b, y, ly);
    for (int k = 0; k < 3; k++) {
        if (lx[k] != ly[k]) return lx[k] < ly[k] ? -1 : 1;
        const int c = memcmp(x[k], y[k], (size_t)lx[k]);
        if (c) return c < 0 ? -1 : 1;
    }
    return 0;
}

// ---- reading the card ------------------------------------------------------------------
// The folders one at a time, as card_dirs[] fills up: one listing open.
static fs_dir_t listing;
static bool listing_open;
static int listing_dir;
static uint8_t dir_depth[DIRS_MAX];

#define LEFT_MAX 16
static struct {
    uint8_t dir;
    char name[FILE_LEN];                // the plugin's (SMS.CVP)
} left[LEFT_MAX];
static int nleft;

static void leftover(uint8_t dir, const char *file, const char *tail) {
    char name[FILE_LEN];
    snprintf(name, sizeof name, "%.*s", (int)(strlen(file) - strlen(tail)), file);
    for (int k = 0; k < nleft; k++)
        if (left[k].dir == dir && same(left[k].name, name)) return;
    if (nleft == LEFT_MAX) return;
    left[nleft].dir = dir;
    snprintf(left[nleft].name, sizeof left[nleft].name, "%s", name);
    nleft++;
}

void card_scan_start(void) {
    card_ndirs = card_n = nleft = 0;
    card_more = false;
    card_firmware[0] = 0;
    listing_open = false;
    listing_dir = 0;
    fs_file_t e;
    if (fs_find(&card_fs, "/PLUGINS", &e) != FS_OK || !e.is_dir) return;
    snprintf(card_dirs[0], DIR_LEN, "/%s", e.name);     // as the card spells it
    dir_depth[0] = 0;
    card_ndirs = 1;
}

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

// CART.TXT: lines of "key value" (card.js cartTxt): the firmware's
static void read_cart_txt(const fs_file_t *e) {
    if (e->size == 0 || e->size > 4096 || fs_open(&card_fs, e) != FS_OK) return;
    const uint32_t lba = fs_lba(&card_fs, 0);
    if (!lba || !cvsd_read(lba, sec)) return;
    const uint32_t n = e->size < 512 ? (uint32_t)e->size : 512;
    for (uint32_t i = 0; i < n;) {
        uint32_t end = i;
        while (end < n && sec[end] != '\n') end++;
        const char *p = (const char *)sec + i, *stop = (const char *)sec + end;
        while (p < stop && is_space(*p)) p++;
        const char *key = p;
        while (p < stop && !is_space(*p)) p++;
        const int klen = (int)(p - key);
        while (p < stop && is_space(*p)) p++;
        while (stop > p && is_space(stop[-1])) stop--;
        if (klen == 8 && !strncasecmp(key, "firmware", 8) && stop > p) {
            snprintf(card_firmware, sizeof card_firmware, "%.*s", (int)(stop - p), p);
            return;
        }
        i = end + 1;
    }
}

bool card_scan_step(void) {
    for (int k = 0; k < 4; k++) {
        if (!listing_open) {
            if (listing_dir >= card_ndirs) return true;
            if (fs_dir_open_path(&card_fs, &listing, card_dirs[listing_dir]) != FS_OK) {
                listing_dir++;
                continue;
            }
            listing_open = true;
        }
        fs_file_t e;
        if (fs_dir_next(&card_fs, &listing, &e) <= 0) {
            listing_open = false;
            listing_dir++;
            continue;
        }
        const char *name = listing.lname;
        const uint8_t dir = (uint8_t)listing_dir, depth = dir_depth[listing_dir];
        if (name[0] == '.') continue;                       // macOS's ._ files and the like
        if (e.is_dir) {
            if (depth + 1 >= DEPTH_MAX || card_ndirs == DIRS_MAX) continue;      // folders 8 deep at most
            if (strlen(card_dirs[dir]) + 1 + strlen(name) >= DIR_LEN) continue;
            snprintf(card_dirs[card_ndirs], DIR_LEN, "%s/%.*s", card_dirs[dir], DIR_LEN - 2, name);
            dir_depth[card_ndirs++] = (uint8_t)(depth + 1);
            continue;
        }
        if (strlen(name) >= FILE_LEN) continue;
        if (ends_with(name, ".CVP.OK")) { leftover(dir, name, ".OK"); continue; }
        if (ends_with(name, ".CVP.PART")) { leftover(dir, name, ".PART"); continue; }
        if (depth == 0 && same(name, "CART.TXT")) { read_cart_txt(&e); continue; }
        if (!ends_with(name, ".CVP")) continue;
        if (card_n == CARD_MAX) { card_more = true; continue; }
        card_plugin_t *p = &card_plugins[card_n];
        memset(p, 0, sizeof *p);
        p->dir = dir;
        snprintf(p->file, sizeof p->file, "%.*s", FILE_LEN - 1, name);
        p->size = e.size > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)e.size;
        memset(sec, 0, sizeof sec);
        if (p->size && fs_open(&card_fs, &e) == FS_OK) {
            const uint32_t lba = fs_lba(&card_fs, 0);
            if (!lba || !cvsd_read(lba, sec)) memset(sec, 0, sizeof sec);
        }
        cvp_parse(sec, p->size, &p->h);
        card_n++;
    }
    return false;
}

void card_path(const card_plugin_t *p, char *out, int max) {
    snprintf(out, (size_t)max, "%s/%s", card_dirs[p->dir] + 1, p->file);
}

// ---- files -------------------------------------------------------------------------------
bool card_exists(const char *dir, const char *name, uint32_t *size) {
    char path[DIR_LEN + FILE_LEN + 8];
    join(path, sizeof path, dir, name);
    fs_file_t e;
    if (fs_find(&card_fs, path, &e) != FS_OK || e.is_dir) return false;
    if (size) *size = (uint32_t)e.size;
    return true;
}

int card_delete(const char *dir, const char *name) {
    uint16_t n16[FILE_LEN];
    return fs_delete(&card_fs, dir, n16, name16(name, n16, FILE_LEN));
}

int card_rename(const char *dir, const char *from, const char *to) {
    uint16_t a[FILE_LEN], b[FILE_LEN];
    const int na = name16(from, a, FILE_LEN), nb = name16(to, b, FILE_LEN);
    return fs_rename(&card_fs, dir, a, na, b, nb);
}

int card_mkdirs(const char *path) {
    char up[DIR_LEN] = "/";
    for (const char *p = path; *p;) {
        if (*p == '/') {
            p++;
            continue;
        }
        uint16_t name[FILE_LEN];
        int n = 0;
        for (; p[n] && p[n] != '/' && n < FILE_LEN; n++) name[n] = (uint8_t)p[n];
        fs_file_t dir;
        bool made;
        const int r = fs_mkdir(&card_fs, up, name, n, &dir, &made);
        if (r != FS_OK) return r;
        p += n;
        snprintf(up, sizeof up, "%.*s", (int)(p - path), path);
    }
    return FS_OK;
}

bool card_head(const char *dir, const char *name, uint8_t out[512], uint32_t *size) {
    char path[DIR_LEN + FILE_LEN + 8];
    join(path, sizeof path, dir, name);
    fs_file_t e;
    memset(out, 0, 512);
    if (fs_mount(&src_fs, cvsd_read) != FS_OK || fs_find(&src_fs, path, &e) != FS_OK || e.is_dir || !e.size ||
        fs_open(&src_fs, &e) != FS_OK)
        return false;
    const uint32_t lba = fs_lba(&src_fs, 0);
    if (!lba || !cvsd_read(lba, out)) return false;
    if (size) *size = (uint32_t)e.size;
    return true;
}

bool card_ro_open(const char *dir, const char *name, uint32_t *size) {
    char path[DIR_LEN + FILE_LEN + 8];
    join(path, sizeof path, dir, name);
    fs_file_t e;
    if (fs_mount(&src_fs, cvsd_read) != FS_OK || fs_find(&src_fs, path, &e) != FS_OK || e.is_dir || !e.size ||
        fs_open(&src_fs, &e) != FS_OK)
        return false;
    if (size) *size = (uint32_t)e.size;
    return true;
}

bool card_ro_read(uint32_t sector, uint8_t out[512]) {
    const uint32_t lba = fs_lba(&src_fs, sector);
    return lba && cvsd_read(lba, out);
}

// ---- the mark ----------------------------------------------------------------------------
static const char MARK_HEAD[] = "parrot-update 1\n";

static bool hex32(const char *s, uint8_t out[32]) {
    for (int i = 0; i < 64; i++) {
        const char c = s[i];
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = (uint8_t)(i & 1 ? out[i / 2] | v : v << 4);
    }
    return true;
}

int card_mark(const char *dir, const char *name, uint32_t size, const uint8_t sha256[32]) {
    char mark[FILE_LEN + 4];
    snprintf(mark, sizeof mark, "%s.OK", name);
    card_delete(dir, mark);
    uint16_t n16[FILE_LEN + 4];
    const int n = name16(mark, n16, FILE_LEN + 4);
    fs_file_t f;
    bool made;
    int r = fs_create(&card_fs, dir, n16, n, 512, &f, &made);
    if (r != FS_OK) return r;
    if ((r = fs_open(&card_fs, &f)) != FS_OK) return r;
    memset(sec, 0, sizeof sec);
    int at = snprintf((char *)sec, sizeof sec, "%ssize %lu\nsha256 ", MARK_HEAD, (unsigned long)size);
    for (int i = 0; i < 32; i++) at += snprintf((char *)sec + at, sizeof sec - (size_t)at, "%02x", sha256[i]);
    snprintf((char *)sec + at, sizeof sec - (size_t)at, "\nfile %s\n", name);
    return fs_write_sec(&card_fs, 0, sec);
}

// the mark of dir/name: its size and SHA-256, false if there's none or it's torn
static bool read_mark(const char *dir, const char *name, uint32_t *size, uint8_t sha[32]) {
    char path[DIR_LEN + FILE_LEN + 8];
    snprintf(path, sizeof path, "%s/%s.OK", strcmp(dir, "/") ? dir : "", name);
    fs_file_t e;
    if (fs_mount(&src_fs, cvsd_read) != FS_OK || fs_find(&src_fs, path, &e) != FS_OK || e.is_dir || e.size != 512 ||
        fs_open(&src_fs, &e) != FS_OK)
        return false;
    const uint32_t lba = fs_lba(&src_fs, 0);
    if (!lba || !cvsd_read(lba, sec)) return false;
    sec[511] = 0;
    const char *s = (const char *)sec;
    if (strncmp(s, MARK_HEAD, sizeof MARK_HEAD - 1)) return false;
    // "size N", "sha256 HEX", "file NAME": a line each
    const char *f = strstr(s, "\nsize ");
    if (!f) return false;
    uint64_t sz = 0;
    for (f += 6; *f >= '0' && *f <= '9' && sz <= 0xFFFFFFFFu; f++) sz = sz * 10 + (uint64_t)(*f - '0');
    if (*f != '\n' || !sz || sz > 0xFFFFFFFFu) return false;
    if (!(f = strstr(s, "\nsha256 ")) || !hex32(f + 8, sha) || f[8 + 64] != '\n') return false;
    if (!(f = strstr(s, "\nfile "))) return false;
    char file[FILE_LEN];
    int k = 0;
    for (f += 6; *f && *f != '\n' && k < FILE_LEN - 1; f++) file[k++] = *f;
    file[k] = 0;
    if (!same(file, name)) return false;
    *size = (uint32_t)sz;
    return true;
}

// ---- hashing and copying, a few sectors a call -------------------------------------------
enum { SUB_NONE, SUB_HASH, SUB_COPY };
static struct {
    int kind;
    uint32_t size, nsec, at;            // bytes; sectors; the next sector
    sha256_t sha;
    bool back;                          // a copy: reading the copy back
    int result;                         // when done: CARD_DONE or an error
    bool done;
    uint8_t got[32];
} sub;

// dir/name's SHA-256 over size bytes (src_fs)
static int hash_start(const char *dir, const char *name, uint32_t size) {
    char path[DIR_LEN + FILE_LEN + 8];
    join(path, sizeof path, dir, name);
    memset(&sub, 0, sizeof sub);
    sub.kind = SUB_HASH;
    fs_file_t e;
    if (fs_mount(&src_fs, cvsd_read) != FS_OK || fs_find(&src_fs, path, &e) != FS_OK || e.is_dir) return CARD_E_IO;
    if (e.size != size) {                               // not the size it should be: not the file
        sub.done = true;
        sub.result = CARD_DONE;
        memset(sub.got, 0, 32);
        sub.got[0] = 1;
        return CARD_DONE;
    }
    if (fs_open(&src_fs, &e) != FS_OK) return CARD_E_IO;
    sub.size = size;
    sub.nsec = (size + 511) / 512;
    sha256_start(&sub.sha);
    return CARD_DONE;
}

// copy dir/from to a new dir/to, the first sector last, then read the copy back
static int copy_start(const char *dir, const char *from, const char *to, uint32_t size) {
    char path[DIR_LEN + FILE_LEN + 8];
    join(path, sizeof path, dir, from);
    memset(&sub, 0, sizeof sub);
    sub.kind = SUB_COPY;
    fs_file_t e, f;
    if (fs_mount(&src_fs, cvsd_read) != FS_OK || fs_find(&src_fs, path, &e) != FS_OK || e.is_dir ||
        fs_open(&src_fs, &e) != FS_OK)
        return CARD_E_IO;
    uint16_t n16[FILE_LEN];
    bool made = false;
    const int r = fs_create(&card_fs, dir, n16, name16(to, n16, FILE_LEN), size, &f, &made);
    if (r == FS_EFULL) return CARD_E_FULL;
    if (r != FS_OK || !made || fs_open(&card_fs, &f) != FS_OK) return CARD_E_IO;
    // Its first sector zeroed first: its clusters may be the old plugin's, and
    // until the copy ends the menu must see "not a plugin", not the old header.
    memset(sec, 0, sizeof sec);
    if (fs_write_sec(&card_fs, 0, sec) != FS_OK) return CARD_E_IO;
    sub.size = size;
    sub.nsec = (size + 511) / 512;
    sub.at = sub.nsec > 1 ? 1 : 0;
    return CARD_DONE;
}

static void sub_step(void) {
    if (sub.done) return;
    for (int k = 0; k < (sub.kind == SUB_COPY && !sub.back ? 4 : 8); k++) {
        if (sub.kind == SUB_HASH || sub.back) {
            fs_t *fs = sub.kind == SUB_HASH ? &src_fs : &card_fs;
            if (sub.at == sub.nsec) {
                sha256_end(&sub.sha, sub.got);
                sub.done = true;
                return;
            }
            const uint32_t lba = fs_lba(fs, sub.at);
            if (!lba || !cvsd_read(lba, sec)) {
                sub.result = CARD_E_IO;
                sub.done = true;
                return;
            }
            const uint32_t left = sub.size - sub.at * 512;
            sha256_add(&sub.sha, sec, left < 512 ? left : 512);
            sub.at++;
            continue;
        }
        // copying: 1 .. n-1, then 0; then back
        const uint32_t lba = fs_lba(&src_fs, sub.at);
        if (!lba || !cvsd_read(lba, sec) || fs_write_sec(&card_fs, sub.at, sec) != FS_OK) {
            sub.result = CARD_E_IO;
            sub.done = true;
            return;
        }
        if (sub.at == 0) {
            sub.back = true;
            sub.at = 0;
            sha256_start(&sub.sha);
            return;
        }
        sub.at = sub.at + 1 == sub.nsec ? 0 : sub.at + 1;
    }
}

static int sub_percent(void) {
    if (!sub.nsec) return 100;
    if (sub.kind == SUB_HASH) return (int)(100u * sub.at / sub.nsec);
    if (sub.back) return 50 + (int)(50u * sub.at / sub.nsec);
    return (int)(50u * (sub.at ? sub.at : sub.nsec) / sub.nsec);
}

// ---- putting a plugin in place -----------------------------------------------------------
enum { P_IDLE, P_START, P_PART_HASHED, P_PART_OK, P_TMP_HASHED, P_TMP_OK, P_T_HASHED, P_COPIED, P_T_FINAL, P_END };
static struct {
    int state, result;
    char dir[DIR_LEN];
    char name[FILE_LEN], part[FILE_LEN + 8], mark[FILE_LEN + 8], tmp[FILE_LEN + 8];
    bool part_good;
    uint32_t size;
    uint8_t sha[32];
    bool t_there;
    const char *what;
} job;

void card_place_start(const char *dir, const char *name, bool part_good) {
    memset(&job, 0, sizeof job);
    snprintf(job.dir, sizeof job.dir, "%s", dir);
    snprintf(job.name, sizeof job.name, "%s", name);
    snprintf(job.part, sizeof job.part, "%s.PART", name);
    snprintf(job.mark, sizeof job.mark, "%s.OK", name);
    tmp_name(name, job.tmp, sizeof job.tmp);
    job.part_good = part_good;
    job.state = P_START;
    job.result = CARD_BUSY;
    job.what = "";
}

static void end(int result, const char *what) {
    job.result = result;
    job.what = what;
    job.state = P_END;
}

// FS_OK or not there: fine; anything else: the card
static bool gone(int r) { return r == FS_OK || r == FS_ENOFILE; }

int card_job_step(void) {
    int r;
    switch (job.state) {
    case P_IDLE:
    case P_END:
        return job.result;
    case P_START: {
        uint32_t size;
        const bool part = card_exists(job.dir, job.part, &size);
        const bool tmp = card_exists(job.dir, job.tmp, NULL);
        job.t_there = card_exists(job.dir, job.name, NULL);
        if (!read_mark(job.dir, job.name, &job.size, job.sha)) {
            // no mark, or a torn one: a download cut off. The plugin as it was stays.
            if (part && !gone(card_delete(job.dir, job.part))) { end(CARD_E_IO, ""); break; }
            if (!gone(card_delete(job.dir, job.mark))) { end(CARD_E_IO, ""); break; }
            end(CARD_E_GONE, "");
            break;
        }
        if (part) {
            if (job.part_good) { job.state = P_PART_OK; break; }
            if ((r = hash_start(job.dir, job.part, job.size)) != CARD_DONE) { end(r, ""); break; }
            job.state = P_PART_HASHED;
        } else if (tmp) {
            if ((r = hash_start(job.dir, job.tmp, job.size)) != CARD_DONE) { end(r, ""); break; }
            job.state = P_TMP_HASHED;
        } else if (job.t_there) {               // cut after the copy, before the mark went: check it
            if ((r = hash_start(job.dir, job.name, job.size)) != CARD_DONE) { end(r, ""); break; }
            job.state = P_T_FINAL;
        } else {
            end(gone(card_delete(job.dir, job.mark)) ? CARD_E_GONE : CARD_E_IO, "");
        }
        break;
    }
    case P_PART_HASHED:
        sub_step();
        if (!sub.done) break;
        if (sub.result != CARD_DONE) { end(sub.result, ""); break; }
        if (memcmp(sub.got, job.sha, 32)) {             // not what the mark says: not ours to use
            card_delete(job.dir, job.part);
            card_delete(job.dir, job.mark);
            end(CARD_E_MATCH, "");
            break;
        }
        job.state = P_PART_OK;
        break;
    case P_PART_OK:
        if (!job.t_there) {                             // a new plugin: its name, and done
            if (card_rename(job.dir, job.part, job.name) != FS_OK) { end(CARD_E_IO, ""); break; }
            card_delete(job.dir, job.mark);
            end(CARD_DONE, "Added");
            break;
        }
        if (!gone(card_delete(job.dir, job.tmp))) { end(CARD_E_IO, ""); break; }
        if (card_rename(job.dir, job.part, job.tmp) != FS_OK) { end(CARD_E_IO, ""); break; }
        job.state = P_TMP_OK;
        break;
    case P_TMP_HASHED:
        sub_step();
        if (!sub.done) break;
        if (sub.result != CARD_DONE) { end(sub.result, ""); break; }
        if (memcmp(sub.got, job.sha, 32)) {
            if (job.t_there) card_delete(job.dir, job.tmp);     // (the plugin is still there)
            card_delete(job.dir, job.mark);
            end(CARD_E_MATCH, "");
            break;
        }
        job.state = P_TMP_OK;
        break;
    case P_TMP_OK:
        if (job.t_there) {                              // the old one, or a copy cut short?
            if ((r = hash_start(job.dir, job.name, job.size)) != CARD_DONE) { end(r, ""); break; }
            job.state = P_T_HASHED;
            break;
        }
        if ((r = copy_start(job.dir, job.tmp, job.name, job.size)) != CARD_DONE) { end(r, ""); break; }
        job.state = P_COPIED;
        break;
    case P_T_HASHED:
        sub_step();
        if (!sub.done) break;
        if (sub.result != CARD_DONE) { end(sub.result, ""); break; }
        if (!memcmp(sub.got, job.sha, 32)) {            // the new one already
            if (!gone(card_delete(job.dir, job.tmp)) || !gone(card_delete(job.dir, job.mark))) { end(CARD_E_IO, ""); break; }
            end(CARD_DONE, "Updated");
            break;
        }
        if (card_delete(job.dir, job.name) != FS_OK) { end(CARD_E_IO, ""); break; }
        job.t_there = false;
        if ((r = copy_start(job.dir, job.tmp, job.name, job.size)) != CARD_DONE) { end(r, ""); break; }
        job.state = P_COPIED;
        break;
    case P_COPIED:
        sub_step();
        if (!sub.done) break;
        if (sub.result != CARD_DONE) { end(sub.result, ""); break; }     // (N-NEW.CVP and the mark stay: next time)
        if (memcmp(sub.got, job.sha, 32)) { end(CARD_E_MATCH, ""); break; }
        if (!gone(card_delete(job.dir, job.tmp)) || !gone(card_delete(job.dir, job.mark))) { end(CARD_E_IO, ""); break; }
        end(CARD_DONE, "Updated");
        break;
    case P_T_FINAL:
        sub_step();
        if (!sub.done) break;
        if (sub.result != CARD_DONE) { end(sub.result, ""); break; }
        if (!gone(card_delete(job.dir, job.mark))) { end(CARD_E_IO, ""); break; }
        end(memcmp(sub.got, job.sha, 32) ? CARD_E_GONE : CARD_DONE, memcmp(sub.got, job.sha, 32) ? "" : "Updated");
        break;
    }
    return job.result;
}

const char *card_job_what(void) { return job.what; }

int card_job_percent(void) {
    switch (job.state) {
    case P_PART_HASHED: case P_TMP_HASHED: case P_T_HASHED: case P_T_FINAL: case P_COPIED: return sub_percent();
    case P_END: return 100;
    default: return 0;
    }
}

int card_leftovers(void) { return nleft; }

bool card_leftover(int k, const char **dir, const char **name) {
    if (k < 0 || k >= nleft) return false;
    *dir = card_dirs[left[k].dir];
    *name = left[k].name;
    return true;
}
