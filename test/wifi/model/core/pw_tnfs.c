/* A read-only TNFS client: MOUNT "/", STAT the path, OPEN it, READ it
 * 512 bytes at a time, CLOSE, UMOUNT. One request is in flight at a time;
 * a lost one is sent again with the same sequence number, so the server
 * answers it again rather than reading on. See pw_tnfs.h. */
#include "pw_tnfs.h"
#include "pw.h"
#include "pw_plat.h"
#include <string.h>
#include <stdio.h>

enum { TS_RESOLVE, TS_MOUNT, TS_STAT, TS_OPEN, TS_READ, TS_ASK };
enum {
    TC_MOUNT = 0x00, TC_UMOUNT = 0x01, TC_READ = 0x21, TC_CLOSE = 0x23,
    TC_STAT = 0x24, TC_OPEN = 0x29
};
#define TE_EAGAIN 0x07
#define TE_EISDIR 0x0D
#define TE_EOF    0x21
#define TNFS_TRIES 6
#define TNFS_RESOLVE_MS 30000u

static uint8_t s_in[PW_TNFS_DGRAM];

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static void finish(pw_tnfs_t *t, int result, int status)
{
    t->state = PW_F_DONE;
    t->result = result;
    t->status = status;
    t->in_flight = 0;
}

static void send_now(pw_tnfs_t *t, uint32_t now)
{
    plat_udp_send(t->udp, t->pkt, t->pkt_len);
    t->t_sent = now;
    t->in_flight = 1;
}

/* a new request: header (session, sequence, command), then body */
static void request(pw_tnfs_t *t, uint8_t cmd, const uint8_t *body, size_t n, uint32_t now)
{
    t->seq++;
    t->pkt[0] = t->sid[0];
    t->pkt[1] = t->sid[1];
    t->pkt[2] = t->seq;
    t->pkt[3] = cmd;
    if (n)
        memcpy(t->pkt + 4, body, n);
    t->pkt_len = (uint16_t)(4 + n);
    t->tries = 1;
    t->ans_in = t->ans_lost = 0;
    t->wait_ms = t->retry_ms;
    send_now(t, now);
}

static void send_path(pw_tnfs_t *t, uint8_t cmd, const uint8_t *before, size_t nb, uint32_t now)
{
    uint8_t b[4 + PW_TNFS_PATH_MAX + 1];
    size_t pl = strlen(t->path);
    if (nb)
        memcpy(b, before, nb);
    memcpy(b + nb, t->path, pl + 1);
    request(t, cmd, b, nb + pl + 1, now);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void pw_tnfs_start(pw_tnfs_t *t, const char *url, size_t n, int want_body, uint32_t now)
{
    memset(t, 0, sizeof *t);
    t->udp = -1;
    t->length = -1;
    t->want_body = (uint8_t)want_body;
    t->max_tries = TNFS_TRIES;
    t->t_start = now;
    t->retry_ms = 1000;
    t->state = PW_F_CONNECT;
    /* tnfs://host[:port]/path */
    static const char sch[] = "tnfs://";
    size_t i = 0;
    for (; i < 7; i++)
        if (i >= n || lower((unsigned char)url[i]) != sch[i]) {
            finish(t, PW_BAD_URL, 0);
            return;
        }
    size_t h = 0;
    while (i < n && url[i] != ':' && url[i] != '/') {
        int c = lower((unsigned char)url[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_') ||
            h >= PW_HOST_MAX) {
            finish(t, PW_BAD_URL, 0);
            return;
        }
        t->host[h++] = (char)c;
        i++;
    }
    t->port = PW_TNFS_PORT;
    if (i < n && url[i] == ':') {
        uint32_t v = 0;
        int d = 0;
        for (i++; i < n && url[i] >= '0' && url[i] <= '9'; i++, d++)
            v = v * 10 + (uint32_t)(url[i] - '0');
        if (!d || d > 5 || !v || v > 65535) {
            finish(t, PW_BAD_URL, 0);
            return;
        }
        t->port = (uint16_t)v;
    }
    size_t pl = n - i;
    if (!h || i >= n || url[i] != '/' || pl > PW_TNFS_PATH_MAX) {
        finish(t, PW_BAD_URL, 0);
        return;
    }
    for (size_t k = 0; k < pl; k++) {
        uint8_t c = (uint8_t)url[i + k];
        if (c < 0x20 || c == 0x7F) {
            finish(t, PW_BAD_URL, 0);
            return;
        }
        t->path[k] = (char)c;
    }
    t->path[pl] = 0;
    char line[PW_HOST_MAX + PW_TNFS_PATH_MAX + 32];
    snprintf(line, sizeof line, "tnfs %s:%u %s", t->host, (unsigned)t->port, t->path);
    plat_log(line);
    t->udp = plat_udp_open(t->host, t->port, 0);
    if (t->udp < 0) {
        finish(t, PW_MEMORY, 0);
        return;
    }
    t->step = TS_RESOLVE;
}

/* an answer to the request in flight */
static void answered(pw_tnfs_t *t, const uint8_t *r, size_t n, uint32_t now)
{
    uint8_t st = r[4];
    if (st == TE_EAGAIN && n >= 7) {
        t->wait_ms = le16(r + 5);       /* the server asks for a pause */
        t->t_sent = now;
        return;
    }
    t->in_flight = 0;
    switch (t->step) {
    case TS_MOUNT:
        if (st) {
            finish(t, PW_TNFS, st);
            return;
        }
        t->sid[0] = r[0];
        t->sid[1] = r[1];
        t->mounted = 1;
        if (n >= 9) {
            uint16_t ms = le16(r + 7);
            t->retry_ms = ms < 500 ? 500 : ms > 3000 ? 3000 : ms;
        }
        if (t->want_body == PW_TNFS_SESSION) {
            t->step = TS_ASK;           /* the owner's requests now */
            t->state = PW_F_BODY;
            return;
        }
        t->step = TS_STAT;
        send_path(t, TC_STAT, NULL, 0, now);
        return;
    case TS_STAT:
        if (st) {
            finish(t, PW_TNFS, st);
            return;
        }
        if (n < 5 + 22) {
            finish(t, PW_TNFS, 0x1B);   /* EPROTO: too short */
            return;
        }
        t->mode = le16(r + 5);
        t->size = le32(r + 11);
        t->mtime = le32(r + 19);
        t->ctime = le32(r + 23);
        t->length = t->size;
        if (!t->want_body) {
            finish(t, PW_OK, 0);
            return;
        }
        if ((t->mode & 0xF000) == 0x4000) {
            finish(t, PW_TNFS, TE_EISDIR);
            return;
        }
        t->step = TS_OPEN;
        {
            static const uint8_t fm[4] = { 0x01, 0x00, 0x00, 0x00 };   /* O_RDONLY, mode 0 */
            send_path(t, TC_OPEN, fm, 4, now);
        }
        return;
    case TS_OPEN:
        if (st || n < 6) {
            finish(t, PW_TNFS, st ? st : 0x1B);
            return;
        }
        t->fd = r[5];
        t->opened = 1;
        t->step = TS_READ;
        t->status = 200;
        t->state = PW_F_BODY;
        return;
    case TS_READ:
        if (st == TE_EOF) {
            t->eof = 1;
            return;
        }
        if (st) {
            finish(t, PW_TNFS, st);
            return;
        }
        {
            size_t got = n >= 7 ? le16(r + 5) : 0;
            if (n < 7 || got > PW_TNFS_BLOCK || 7 + got > n) {
                finish(t, PW_TNFS, 0x1B);
                return;
            }
            if (got == 0) {
                t->eof = 1;
                return;
            }
            memcpy(t->data, r + 7, got);
            t->data_off = 0;
            t->data_len = (uint16_t)got;
        }
        return;
    case TS_ASK:
        if (t->ans) {
            t->ans_len = (uint16_t)(n < t->ans_cap ? n : t->ans_cap);
            memcpy(t->ans, r, t->ans_len);
        }
        t->ans_in = 1;
        return;
    default:
        return;
    }
}

int pw_tnfs_poll(pw_tnfs_t *t, uint32_t now)
{
    if (t->state == PW_F_DONE || t->state == PW_F_IDLE)
        return t->state;
    if (t->step == TS_RESOLVE) {
        int32_t d = 0;
        int st = plat_udp_state(t->udp, &d);
        if (st == PLAT_TCP_OPEN) {
            static const uint8_t mount[] = { 0x02, 0x01, '/', 0, 0, 0 };   /* version 1.2, "/", no user, no password */
            t->step = TS_MOUNT;
            t->sid[0] = t->sid[1] = 0;
            request(t, TC_MOUNT, mount, sizeof mount, now);
        } else if (st == PLAT_TCP_DNS_FAILED) {
            t->detail = d;
            finish(t, PW_DNS, 0);
        } else if (st == PLAT_TCP_FAILED) {
            t->detail = d;
            finish(t, PW_CONNECT, 0);
        } else if (pw_since(now, t->t_start) >= TNFS_RESOLVE_MS) {
            finish(t, PW_DNS, 0);
        }
        return t->state;
    }
    for (int guard = 0; guard < 8 && t->in_flight; guard++) {
        int n = plat_udp_recv(t->udp, s_in, (int)sizeof s_in, NULL, NULL);
        if (n <= 0)
            break;
        if (n < 5 || s_in[2] != t->seq || s_in[3] != t->pkt[3])
            continue;               /* late, or not ours */
        if (t->step != TS_MOUNT && (s_in[0] != t->sid[0] || s_in[1] != t->sid[1]))
            continue;
        answered(t, s_in, (size_t)n, now);
    }
    if (t->in_flight && t->state != PW_F_DONE && pw_since(now, t->t_sent) >= t->wait_ms) {
        if (t->step == TS_ASK && t->tries >= t->max_tries) {
            t->in_flight = 0;
            t->ans_lost = 1;            /* the owner decides */
        } else if (t->tries >= TNFS_TRIES) {
            plat_log("tnfs: no answer");
            finish(t, PW_TIMEOUT, 0);
        } else {
            t->tries++;
            t->wait_ms = t->retry_ms;
            send_now(t, now);
        }
    }
    return t->state;
}

void pw_tnfs_ask(pw_tnfs_t *t, uint8_t cmd, const uint8_t *body, size_t n, int tries, uint32_t now)
{
    if (t->step != TS_ASK || t->state != PW_F_BODY || n > sizeof t->pkt - 4)
        return;
    t->max_tries = (uint8_t)(tries < 1 ? 1 : tries > TNFS_TRIES ? TNFS_TRIES : tries);
    request(t, cmd, body, n, now);
}

int pw_tnfs_read(pw_tnfs_t *t, uint8_t *out, size_t max, uint32_t now)
{
    if (t->state != PW_F_BODY)
        return -1;
    size_t k = 0;
    while (k < max && t->state == PW_F_BODY) {
        if (t->data_off < t->data_len) {
            size_t c = (size_t)(t->data_len - t->data_off);
            if (c > max - k)
                c = max - k;
            memcpy(out + k, t->data + t->data_off, c);
            t->data_off = (uint16_t)(t->data_off + c);
            k += c;
            continue;
        }
        if (t->eof) {
            if (t->body + k == t->size) {
                finish(t, PW_OK, 200);
            } else {
                char line[96];
                snprintf(line, sizeof line, "tnfs: %llu bytes came, STAT said %lu",
                         (unsigned long long)(t->body + k), (unsigned long)t->size);
                plat_log(line);
                finish(t, PW_CUT, 200);
            }
            break;
        }
        if (!t->in_flight) {
            uint8_t b[3] = { t->fd, (uint8_t)PW_TNFS_BLOCK, (uint8_t)(PW_TNFS_BLOCK >> 8) };
            request(t, TC_READ, b, 3, now);
        }
        pw_tnfs_poll(t, now);
        if (t->data_off >= t->data_len && !t->eof)
            break;                  /* the answer isn't in yet */
    }
    t->body += k;
    if (k)
        return (int)k;
    return t->state == PW_F_BODY ? 0 : -1;
}

void pw_tnfs_stop(pw_tnfs_t *t)
{
    if (t->udp >= 0) {
        uint32_t now = plat_ms();
        /* tidy up on the server, without waiting for its answers */
        if (t->opened) {
            uint8_t b = t->fd;
            request(t, TC_CLOSE, &b, 1, now);
        }
        if (t->mounted)
            request(t, TC_UMOUNT, NULL, 0, now);
        plat_udp_close(t->udp);
    }
    t->udp = -1;
    t->opened = t->mounted = 0;
    t->in_flight = 0;
    if (t->state != PW_F_DONE)
        t->state = PW_F_IDLE;
}
