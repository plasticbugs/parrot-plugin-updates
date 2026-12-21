/* TNFS folder listings: see pw_tnfsdir.h and PROTOCOL.md, "TNFS folders".
 *
 * One listing at a time, on its own TNFS session (pw_tnfs.c's, mounted on
 * "/"). With a server that has OPENDIRX (tnfs-protocol.md's extended
 * directory commands) the listing takes two passes, both with the default
 * options (DIROPT 0, DIRSORT 0):
 *
 *   1. OPENDIRX with the pattern "/", which no file name can match. The
 *      document says the pattern applies to files only (DIR_PATTERN makes
 *      it apply to folders too), so this lists the folders: their names
 *      are kept.
 *   2. OPENDIRX with no pattern: every entry, its size and modified time
 *      read with READDIRX, many to an answer. An entry is a folder when
 *      its name was in pass 1.
 *
 * The document names READDIRX's entry flags (DIR among them) without
 * giving their values, so the adapter doesn't read them: the two passes
 * tell the folders apart instead. Where a server's passes can't be
 * trusted (every entry in pass 1, or none in pass 1 but a folder first in
 * pass 2, or more folder names than fit), the adapter STATs entries
 * instead.
 *
 * A server without OPENDIRX (it says no, or doesn't answer twice) is
 * listed with plain OPENDIR and READDIR, one name an answer, and a STAT of
 * each for its size, time and whether it is a folder.
 *
 * Names that start with a dot (".", "..", hidden files) are left out. */
#include "pw_tnfsdir.h"
#include "pw_tnfs.h"
#include "pw_fuji.h"
#include "pw.h"
#include "pw_int.h"
#include "pw_plat.h"
#include <string.h>
#include <stdio.h>

enum {
    TC_OPENDIR = 0x10, TC_READDIR = 0x11, TC_CLOSEDIR = 0x12,
    TC_OPENDIRX = 0x17, TC_READDIRX = 0x18, TC_STAT = 0x24
};
#define TE_EBADF  0x06
#define TE_EPROTO 0x1B
#define TE_EOF    0x21

#define PROBE_TRIES 2           /* OPENDIRX: a server that doesn't know it may not answer */
#define TRIES       6
#define FOLD_MAX    2048        /* pass 1's folder names */
#define IDLE_MS     300000u     /* a listing nobody reads closes */

enum { D_OFF, D_MOUNT, D_X1_OPEN, D_X1_READ, D_X2_OPEN, D_P_OPEN, D_READY, D_FAILED };
enum { W_NONE, W_READ, W_STAT };

static struct {
    pw_tnfs_t s;
    uint8_t phase;              /* D_* */
    uint8_t ext;                /* listed with OPENDIRX */
    uint8_t stat_each;          /* STAT every entry */
    uint8_t check_first;        /* STAT the first entry: is pass 1 right? */
    uint8_t fold_over;          /* not every folder name fit: STAT the others */
    uint8_t handle, handle_ok;
    uint8_t eof;
    uint8_t wait;               /* W_*: what's out to the server */
    uint8_t result, tnfs_err;   /* D_FAILED: why */
    uint16_t count;             /* the server's count, 0xFFFF if not known */
    uint16_t folders;           /* pass 1's count */
    uint32_t used_at;           /* the host's last request */
    char path[PW_TNFS_PATH_MAX + 1];
    char fold[FOLD_MAX];        /* pass 1's names, each with its 0 */
    uint16_t fold_len;
    uint8_t batch[PW_TNFS_DGRAM];   /* the READDIRX answer being walked */
    uint16_t batch_len, batch_at;
    uint8_t batch_left;
    uint8_t ans[PW_TNFS_DGRAM];
    /* the entry being made */
    uint8_t cur_on;             /* cur has a name: it waits for its STAT or for room */
    uint8_t cur_flags;
    uint32_t cur_size, cur_mtime;
    uint8_t cur_len;
    char cur_name[256];
    /* the host's requests */
    uint8_t text;               /* the terminal's dir runs */
    uint8_t open_pending, open_tag;
    uint8_t read_pending, read_tag, read_want, read_count;
    uint16_t read_room, read_len;
    uint32_t read_t0;
    uint8_t reply[PW_MAX_PAYLOAD];
    uint8_t reply_waiting;      /* READDIR's reply didn't fit in the queue: again */
    uint16_t reply_n;
    uint32_t text_entries;
} D;

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void logf2(const char *fmt, int a, int b)
{
    char line[96];
    snprintf(line, sizeof line, fmt, a, b);
    plat_log(line);
}

/* ---- the terminal's lines ---- */

/* Unix time to year, month, day (days from 1970-01-01, proleptic Gregorian) */
static void civil(uint32_t t, int *y, int *m, int *d, int *hh, int *mm)
{
    int32_t z = (int32_t)(t / 86400u) + 719468;
    uint32_t sec = t % 86400u;
    int32_t era = z / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t yy = (int32_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yy + (*m <= 2));
    *hh = (int)(sec / 3600);
    *mm = (int)(sec / 60 % 60);
}

static void text_entry(uint8_t flags, uint32_t size, uint32_t mtime, const char *name, int len)
{
    char line[320];
    int k;
    if (flags & PW_DIR_FOLDER) {
        k = snprintf(line, sizeof line, "%-10s %16s  ", "folder", "");
    } else if (flags & PW_DIR_UNKNOWN) {
        k = snprintf(line, sizeof line, "%-10s %16s  ", "?", "");
    } else {
        int y, m, d, hh, mm;
        civil(mtime, &y, &m, &d, &hh, &mm);
        k = snprintf(line, sizeof line, "%10lu %04d-%02d-%02d %02d:%02d  ", (unsigned long)size, y, m, d, hh, mm);
    }
    if (k < 0)
        return;
    pw_out_text(line);
    pw_out_textn(name, (size_t)len);
    pw_out_text((flags & PW_DIR_FOLDER) ? "/\r\n" : "\r\n");
}

/* ---- the listing's end ---- */

static void close_listing(void)
{
    if (D.phase != D_OFF && D.s.udp >= 0) {
        if (D.handle_ok) {
            uint8_t h = D.handle;
            pw_tnfs_ask(&D.s, TC_CLOSEDIR, &h, 1, 1, plat_ms());   /* not waited for */
        }
        pw_tnfs_stop(&D.s);         /* and UMOUNT */
    }
    D.phase = D_OFF;
    D.handle_ok = 0;
    D.wait = W_NONE;
    D.cur_on = 0;
    D.batch_left = 0;
}

static void text_done(const char *why)
{
    if (!D.text)
        return;
    D.text = 0;
    D.open_pending = D.read_pending = 0;
    if (why) {
        pw_out_text(why);
        pw_out_text("\r\n");
    }
    pw_text_dir_done();
}

static void open_reply(uint8_t result, uint8_t err)
{
    if (!D.open_pending)
        return;
    D.open_pending = 0;
    if (D.text) {
        if (result != PW_OK) {
            char b[96];
            if (result == PW_TNFS)
                snprintf(b, sizeof b, "the server said no (TNFS error %d)", err);
            else
                snprintf(b, sizeof b, "it failed: %s", pw_result_name(result));
            text_done(b);
        } else {
            char b[96];
            if (D.ext)
                snprintf(b, sizeof b, "%u entries (OPENDIRX)\r\n", (unsigned)D.count);
            else
                snprintf(b, sizeof b, "(OPENDIR, READDIR and STAT)\r\n");
            pw_out_text(b);
        }
        return;
    }
    uint8_t r[5];
    r[0] = result;
    r[1] = err;
    r[2] = D.ext ? PW_DIR_EXTENDED : 0;
    r[3] = (uint8_t)D.count;
    r[4] = (uint8_t)(D.count >> 8);
    if (result != PW_OK) {
        r[2] = 0;
        r[3] = r[4] = 0xFF;
    }
    pw_send(PW_R_TNFS_OPENDIR, D.open_tag, r, 5);
}

/* READDIR's reply: what's in D.reply, with the result */
static void read_reply(uint8_t result, uint8_t err, int end)
{
    if (!D.read_pending)
        return;
    if (D.text) {
        /* the entries were printed as they came */
        D.read_count = 0;
        D.read_len = 0;
        D.read_t0 = plat_ms();
        if (result != PW_OK) {
            char b[96];
            if (result == PW_TNFS)
                snprintf(b, sizeof b, "the server said no (TNFS error %d)", err);
            else
                snprintf(b, sizeof b, "it failed: %s", pw_result_name(result));
            D.read_pending = 0;
            close_listing();
            text_done(b);
        } else if (end) {
            char b[48];
            snprintf(b, sizeof b, "%lu entries", (unsigned long)D.text_entries);
            D.read_pending = 0;
            close_listing();
            text_done(b);
        }
        return;
    }
    D.reply[0] = result;
    D.reply[1] = err;
    D.reply[2] = result == PW_OK ? D.read_count : 0;
    D.reply[3] = (uint8_t)(end != 0);
    D.reply_n = (uint16_t)(4 + (result == PW_OK ? D.read_len : 0));
    D.read_pending = 0;
    D.read_count = 0;
    D.read_len = 0;
    if (pw_send(PW_R_TNFS_READDIR, D.read_tag, D.reply, D.reply_n) != 0)
        D.reply_waiting = 1;        /* the queue is full: again from poll */
}

static void fail(int result, int err)
{
    logf2("tnfs dir: %d, tnfs error %d", result, err);
    close_listing();
    D.phase = D_FAILED;
    D.result = (uint8_t)result;
    D.tnfs_err = (uint8_t)err;
    open_reply(D.result, D.tnfs_err);
    read_reply(D.result, D.tnfs_err, 1);
}

/* ---- opening ---- */

static void dirx_open(const char *pattern, int tries, uint32_t now)
{
    uint8_t b[4 + 2 + PW_TNFS_PATH_MAX + 1];
    size_t k = 0;
    b[k++] = 0;                     /* DIROPT: the defaults */
    b[k++] = 0;                     /* DIRSORT: the default */
    b[k++] = 0;                     /* max results: no limit */
    b[k++] = 0;
    size_t pl = strlen(pattern);
    memcpy(b + k, pattern, pl + 1);
    k += pl + 1;
    size_t ql = strlen(D.path);
    memcpy(b + k, D.path, ql + 1);
    k += ql + 1;
    pw_tnfs_ask(&D.s, TC_OPENDIRX, b, k, tries, now);
}

static void plain_open(uint32_t now)
{
    if (D.handle_ok) {
        uint8_t h = D.handle;
        pw_tnfs_ask(&D.s, TC_CLOSEDIR, &h, 1, 1, now);
        D.handle_ok = 0;
    }
    D.phase = D_P_OPEN;
    pw_tnfs_ask(&D.s, TC_OPENDIR, (const uint8_t *)D.path, strlen(D.path) + 1, TRIES, now);
}

static void start(const char *url, size_t n, uint32_t now)
{
    close_listing();
    D.ext = D.stat_each = D.check_first = D.fold_over = 0;
    D.eof = 0;
    D.count = 0xFFFF;
    D.folders = 0;
    D.fold_len = 0;
    D.batch_left = 0;
    D.text_entries = 0;
    D.used_at = now;
    if (!pw_online()) {
        fail(PW_NO_WIFI, 0);
        return;
    }
    pw_tnfs_start(&D.s, url, n, PW_TNFS_SESSION, now);
    D.s.ans = D.ans;
    D.s.ans_cap = sizeof D.ans;
    if (D.s.state == PW_F_DONE) {
        fail(D.s.result, D.s.result == PW_TNFS ? D.s.status : 0);
        return;
    }
    memcpy(D.path, D.s.path, sizeof D.path);
    D.phase = D_MOUNT;
}

/* pass 1's answer: the folder names */
static int fold_add(const uint8_t *a, size_t n)
{
    if (n < 9)
        return -1;
    int c = a[5];
    size_t at = 9;
    for (int i = 0; i < c; i++) {
        if (at + 14 > n)
            return -1;
        const uint8_t *nm = a + at + 13;
        const uint8_t *z = memchr(nm, 0, n - at - 13);
        if (!z)
            return -1;
        size_t len = (size_t)(z - nm);
        at += 13 + len + 1;
        if (!len || nm[0] == '.')
            continue;
        if (D.fold_len + len + 1 > sizeof D.fold) {
            D.fold_over = 1;
            continue;
        }
        memcpy(D.fold + D.fold_len, nm, len + 1);
        D.fold_len = (uint16_t)(D.fold_len + len + 1);
    }
    return c;
}

static int in_fold(const char *name, size_t len)
{
    size_t at = 0;
    while (at < D.fold_len) {
        size_t l = strlen(D.fold + at);
        if (l == len && !memcmp(D.fold + at, name, len))
            return 1;
        at += l + 1;
    }
    return 0;
}

static void opening_poll(uint32_t now)
{
    if (D.phase == D_MOUNT) {
        if (D.s.state == PW_F_BODY) {
            D.phase = D_X1_OPEN;
            dirx_open("/", PROBE_TRIES, now);
        }
        return;
    }
    if (!D.s.ans_in && !D.s.ans_lost)
        return;
    int lost = D.s.ans_lost;
    const uint8_t *a = D.ans;
    size_t n = D.s.ans_len;
    uint8_t st = lost ? 0 : a[4];
    D.s.ans_in = D.s.ans_lost = 0;
    switch (D.phase) {
    case D_X1_OPEN:
        if (!lost && st == 0 && n >= 8) {
            D.handle = a[5];
            D.handle_ok = 1;
            D.folders = le16(a + 6);
            D.phase = D_X1_READ;
            uint8_t b[2] = { D.handle, 0 };
            pw_tnfs_ask(&D.s, TC_READDIRX, b, 2, TRIES, now);
        } else {
            plat_log(lost ? "tnfs dir: no OPENDIRX answer, the plain way" : "tnfs dir: no OPENDIRX, the plain way");
            plain_open(now);
        }
        return;
    case D_X1_READ:
        if (lost) {
            fail(PW_TIMEOUT, 0);
        } else if (st == TE_EOF || (st == 0 && n >= 6 && a[5] == 0)) {
            uint8_t h = D.handle;
            pw_tnfs_ask(&D.s, TC_CLOSEDIR, &h, 1, 1, now);  /* not waited for */
            D.handle_ok = 0;
            D.phase = D_X2_OPEN;
            dirx_open("", TRIES, now);
        } else if (st == 0 && fold_add(a, n) >= 0) {
            uint8_t b[2] = { D.handle, 0 };
            pw_tnfs_ask(&D.s, TC_READDIRX, b, 2, TRIES, now);
        } else {
            plat_log("tnfs dir: READDIRX went wrong, the plain way");
            plain_open(now);
        }
        return;
    case D_X2_OPEN:
        if (lost) {
            fail(PW_TIMEOUT, 0);
        } else if (st == 0 && n >= 8) {
            D.handle = a[5];
            D.handle_ok = 1;
            D.count = le16(a + 6);
            D.ext = 1;
            if (D.count && D.folders >= D.count)
                D.stat_each = 1;        /* every entry a folder? perhaps the pattern was ignored */
            else if (!D.folders && D.count)
                D.check_first = 1;      /* no folders? the first entry says */
            logf2("tnfs dir: OPENDIRX, %d folders of %d", D.folders, D.count);
            D.phase = D_READY;
            open_reply(PW_OK, 0);
        } else {
            fail(PW_TNFS, st ? st : TE_EPROTO);
        }
        return;
    case D_P_OPEN:
        if (lost) {
            fail(PW_TIMEOUT, 0);
        } else if (st == 0 && n >= 6) {
            D.handle = a[5];
            D.handle_ok = 1;
            D.ext = 0;
            D.stat_each = 1;
            D.count = 0xFFFF;
            plat_log("tnfs dir: OPENDIR");
            D.phase = D_READY;
            open_reply(PW_OK, 0);
        } else {
            fail(PW_TNFS, st ? st : TE_EPROTO);
        }
        return;
    default:
        return;
    }
}

/* ---- reading ---- */

/* the next entry of the READDIRX answer into cur: 1, 0 none left, -1 bad */
static int batch_next(void)
{
    while (D.batch_left) {
        if (D.batch_at + 14 > D.batch_len)
            return -1;
        const uint8_t *e = D.batch + D.batch_at;
        const uint8_t *nm = e + 13;
        const uint8_t *z = memchr(nm, 0, (size_t)(D.batch_len - D.batch_at - 13));
        if (!z)
            return -1;
        size_t len = (size_t)(z - nm);
        D.batch_at = (uint16_t)(D.batch_at + 13 + len + 1);
        D.batch_left--;
        if (!len || nm[0] == '.' || len > 255)
            continue;
        D.cur_on = 1;
        D.cur_flags = 0;
        D.cur_size = le32(e + 1);
        D.cur_mtime = le32(e + 5);
        D.cur_len = (uint8_t)len;
        memcpy(D.cur_name, nm, len);
        D.cur_name[len] = 0;
        return 1;
    }
    return 0;
}

/* 1: cur waits for its STAT (sent); 0: cur is complete */
static int cur_stat(uint32_t now)
{
    char p[PW_TNFS_PATH_MAX + 1];
    size_t pl = strlen(D.path);
    int slash = pl && D.path[pl - 1] == '/';
    if (pl + (size_t)!slash + D.cur_len > PW_TNFS_PATH_MAX) {
        D.cur_flags = PW_DIR_UNKNOWN;
        return 0;
    }
    memcpy(p, D.path, pl);
    if (!slash)
        p[pl++] = '/';
    memcpy(p + pl, D.cur_name, D.cur_len);
    p[pl + D.cur_len] = 0;
    pw_tnfs_ask(&D.s, TC_STAT, (const uint8_t *)p, pl + D.cur_len + 1, TRIES, now);
    D.wait = W_STAT;
    return 1;
}

/* cur has a name: is it a folder? 1 if a STAT went for it */
static int cur_decide(uint32_t now)
{
    if (D.stat_each || D.check_first || (D.fold_over && !in_fold(D.cur_name, D.cur_len)))
        return cur_stat(now);
    D.cur_flags = in_fold(D.cur_name, D.cur_len) ? PW_DIR_FOLDER : 0;
    return 0;
}

/* cur into the reply: 0 if there's no room for it */
static int cur_put(void)
{
    if (D.text) {
        text_entry(D.cur_flags, D.cur_size, D.cur_mtime, D.cur_name, D.cur_len);
        D.text_entries++;
        D.read_count++;
        return 1;
    }
    size_t need = 10u + D.cur_len;
    if (4u + D.read_len + need > D.read_room)
        return 0;
    uint8_t *q = D.reply + 4 + D.read_len;
    q[0] = D.cur_flags;
    put32(q + 1, D.cur_size);
    put32(q + 5, D.cur_mtime);
    q[9] = D.cur_len;
    memcpy(q + 10, D.cur_name, D.cur_len);
    D.read_len = (uint16_t)(D.read_len + need);
    D.read_count++;
    return 1;
}

/* the server's answer to what was out */
static void answered(uint32_t now)
{
    const uint8_t *a = D.ans;
    size_t n = D.s.ans_len;
    uint8_t st = a[4];
    uint8_t w = D.wait;
    D.wait = W_NONE;
    D.s.ans_in = 0;
    if (w == W_STAT) {
        if (st == 0 && n >= 27) {
            uint16_t mode = le16(a + 5);
            int folder = (mode & 0xF000) == 0x4000;
            D.cur_flags = folder ? PW_DIR_FOLDER : 0;
            D.cur_size = le32(a + 11);
            D.cur_mtime = le32(a + 19);
            if (D.check_first) {
                D.check_first = 0;
                if (folder) {
                    D.stat_each = 1;    /* pass 1 missed a folder: STAT them all */
                    plat_log("tnfs dir: pass 1 missed a folder, a STAT for each");
                }
            }
        } else {
            D.cur_flags = PW_DIR_UNKNOWN;
            if (!D.ext)
                D.cur_size = D.cur_mtime = 0;
        }
        return;
    }
    /* W_READ */
    if (st == TE_EOF) {
        D.eof = 1;
        return;
    }
    if (st) {
        fail(PW_TNFS, st);
        return;
    }
    if (D.ext) {
        if (n < 9 || a[5] == 0) {
            D.eof = 1;              /* nothing more (a server that says so this way) */
            return;
        }
        memcpy(D.batch, a, n);
        D.batch_len = (uint16_t)n;
        D.batch_at = 9;
        D.batch_left = a[5];
        return;
    }
    /* READDIR: one name */
    const uint8_t *z = n > 5 ? memchr(a + 5, 0, n - 5) : NULL;
    size_t len = z ? (size_t)(z - (a + 5)) : (n > 5 ? n - 5 : 0);
    if (!len || a[5] == '.' || len > 255)
        return;                     /* left out: ask for the next */
    D.cur_on = 1;
    D.cur_flags = 0;
    D.cur_size = D.cur_mtime = 0;
    D.cur_len = (uint8_t)len;
    memcpy(D.cur_name, a + 5, len);
    D.cur_name[len] = 0;
    cur_decide(now);
}

static void ready_poll(uint32_t now)
{
    if (!D.read_pending)
        return;                     /* nothing asked: no reading ahead */
    for (int guard = 0; guard < 300 && D.phase == D_READY; guard++) {
        if (D.wait != W_NONE) {
            if (D.s.ans_lost) {
                D.s.ans_lost = 0;
                D.wait = W_NONE;
                fail(PW_TIMEOUT, 0);
                return;
            }
            if (!D.s.ans_in)
                break;              /* the server's answer isn't in yet */
            answered(now);
            continue;
        }
        if (D.cur_on) {
            if (!cur_put()) {
                read_reply(PW_OK, 0, 0);    /* full: the rest next time */
                return;
            }
            D.cur_on = 0;
            if ((D.read_want && D.read_count >= D.read_want && !D.text) ||
                (!D.text && 4u + D.read_len + 11u > D.read_room)) {
                read_reply(PW_OK, 0, 0);
                return;
            }
            continue;
        }
        if (D.ext && D.batch_left) {
            int r = batch_next();
            if (r < 0) {
                fail(PW_TNFS, TE_EPROTO);
                return;
            }
            if (r > 0)
                cur_decide(now);
            continue;
        }
        if (D.eof) {
            read_reply(PW_OK, 0, 1);
            return;
        }
        if (D.ext) {
            uint8_t b[2] = { D.handle, 0 };
            pw_tnfs_ask(&D.s, TC_READDIRX, b, 2, TRIES, now);
        } else {
            uint8_t b = D.handle;
            pw_tnfs_ask(&D.s, TC_READDIR, &b, 1, TRIES, now);
        }
        D.wait = W_READ;
        break;
    }
    if (D.read_pending && D.read_count && !D.text && pw_since(now, D.read_t0) >= PW_DIR_WAIT_MS)
        read_reply(PW_OK, 0, 0);
}

void pw_tnfsdir_poll(uint32_t now)
{
    if (D.reply_waiting && pw_send(PW_R_TNFS_READDIR, D.read_tag, D.reply, D.reply_n) == 0)
        D.reply_waiting = 0;
    if (D.phase == D_OFF || D.phase == D_FAILED)
        return;
    if (!D.text && !D.read_pending && D.phase == D_READY && pw_since(now, D.used_at) >= IDLE_MS) {
        plat_log("tnfs dir: nobody read it for 5 minutes: closed");
        close_listing();
        return;
    }
    pw_tnfs_poll(&D.s, now);
    if (D.s.state == PW_F_DONE) {
        fail(D.s.result, D.s.result == PW_TNFS ? D.s.status : 0);
        return;
    }
    if (D.phase == D_READY)
        ready_poll(now);
    else
        opening_poll(now);
}

/* ---- the host's requests ---- */

static int busy_now(void)
{
    return D.open_pending || D.read_pending || D.reply_waiting || D.text;
}

void pw_tnfsdir_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    uint32_t now = plat_ms();
    switch (type) {
    case PW_T_TNFS_OPENDIR:
        /* URL: u16 length, then the URL */
        if (n < 2 || 2u + le16(p) != n) {
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
            return;
        }
        if (busy_now()) {
            pw_send_error(tag, PW_ERR_BUSY, type);
            return;
        }
        D.open_pending = 1;
        D.open_tag = tag;
        start((const char *)p + 2, (size_t)(n - 2), now);
        return;
    case PW_T_TNFS_READDIR: {
        /* entries wanted (u8, 0: as many as fit), room (u16) */
        uint16_t room = n == 3 ? le16(p + 1) : 0;
        if (n != 3 || room < PW_DIR_ROOM_MIN || room > PW_MAX_PAYLOAD) {
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
            return;
        }
        if (busy_now()) {
            pw_send_error(tag, PW_ERR_BUSY, type);
            return;
        }
        D.read_pending = 1;
        D.read_tag = tag;
        D.read_want = p[0];
        D.read_room = room;
        D.read_count = 0;
        D.read_len = 0;
        D.read_t0 = now;
        D.used_at = now;
        if (D.phase == D_FAILED)
            read_reply(D.result, D.tnfs_err, 1);
        else if (D.phase != D_READY)
            read_reply(PW_TNFS, TE_EBADF, 1);   /* no folder open */
        else
            ready_poll(now);
        return;
    }
    case PW_T_TNFS_CLOSEDIR: {
        if (n) {
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
            return;
        }
        open_reply(PW_CANCELLED, 0);
        read_reply(PW_CANCELLED, 0, 1);
        D.reply_waiting = 0;
        close_listing();
        uint8_t r = 0;
        pw_send(PW_R_TNFS_CLOSEDIR, tag, &r, 1);
        return;
    }
    default:
        return;
    }
}

void pw_tnfsdir_reset(void)
{
    D.open_pending = D.read_pending = 0;
    D.reply_waiting = 0;
    D.text = 0;
    close_listing();
}

/* ---- the terminal ---- */

void pw_tnfsdir_text(const char *url, size_t n)
{
    if (busy_now()) {
        pw_out_text("a listing runs already\r\n");
        pw_text_dir_done();
        return;
    }
    D.text = 1;
    D.open_pending = 1;
    D.read_pending = 1;             /* and reading, as soon as it is open */
    D.read_want = 0;
    D.read_room = PW_MAX_PAYLOAD;
    D.read_count = 0;
    D.read_len = 0;
    D.read_t0 = plat_ms();
    start(url, n, plat_ms());
}

int pw_tnfsdir_text_running(void)
{
    return D.text;
}

void pw_tnfsdir_text_stop(void)
{
    if (!D.text)
        return;
    D.open_pending = D.read_pending = 0;
    close_listing();
    text_done("stopped");
}
