/* See pw_mdns.h. Written from RFC 6762 (multicast DNS) and RFC 1035's
 * message format. One name, one A record. An AAAA question gets an NSEC
 * record that says there's only an A, so a phone doesn't wait for one. */
#include "pw_mdns.h"
#include "pw_plat.h"
#include <string.h>
#include <stdio.h>

enum { OFF, PROBING, OURS };
#define T_A     1
#define T_AAAA  28
#define T_NSEC  47
#define T_ANY   255
#define TTL     120u
#define PKT_MAX 512

static struct {
    uint8_t state;
    uint8_t ip[4];
    uint8_t tries;              /* names given up */
    uint8_t sent;               /* probes, then announcements, sent */
    uint32_t next;
    char label[16];             /* "parrot" */
    char name[24];              /* "parrot.local" */
} M;

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static void set_label(void)
{
    if (M.tries == 0) {
        strcpy(M.label, "parrot");
    } else {
        uint8_t id[8], r[2];
        plat_board_id(id);
        memcpy(r, id + 6, 2);
        if (M.tries > 1)            /* somebody has that one too */
            plat_random(r, 2);
        snprintf(M.label, sizeof M.label, "parrot-%02x%02x", r[0], r[1]);
    }
    snprintf(M.name, sizeof M.name, "%s.local", M.label);
}

/* ---- packets out ---- */

static int put16(uint8_t *p, int at, uint16_t v)
{
    p[at] = (uint8_t)(v >> 8);
    p[at + 1] = (uint8_t)v;
    return at + 2;
}

static int put_name(uint8_t *p, int at)
{
    int n = (int)strlen(M.label);
    p[at++] = (uint8_t)n;
    memcpy(p + at, M.label, (size_t)n);
    at += n;
    memcpy(p + at, "\5local", 7);   /* with the root's 0 */
    return at + 7;
}

static int put_head(uint8_t *p, uint16_t id, uint16_t flags, int qd, int an, int ns)
{
    int at = put16(p, 0, id);
    at = put16(p, at, flags);
    at = put16(p, at, (uint16_t)qd);
    at = put16(p, at, (uint16_t)an);
    at = put16(p, at, (uint16_t)ns);
    return put16(p, at, 0);
}

static int put_rr(uint8_t *p, int at, uint16_t type, uint16_t cls, uint32_t ttl)
{
    at = put_name(p, at);
    at = put16(p, at, type);
    at = put16(p, at, cls);
    at = put16(p, at, (uint16_t)(ttl >> 16));
    at = put16(p, at, (uint16_t)ttl);
    if (type == T_A) {
        at = put16(p, at, 4);
        memcpy(p + at, M.ip, 4);
        return at + 4;
    }
    /* NSEC: the next name is this one, and a bitmap with A (type 1) in it */
    int len_at = at;
    at = put_name(p, at + 2);
    p[at++] = 0;
    p[at++] = 1;
    p[at++] = 0x40;
    put16(p, len_at, (uint16_t)(at - len_at - 2));
    return at;
}

static void send_probe(void)
{
    uint8_t p[128];
    int at = put_head(p, 0, 0, 1, 0, 1);
    at = put_name(p, at);
    at = put16(p, at, T_ANY);
    at = put16(p, at, 1);
    at = put_rr(p, at, T_A, 1, TTL);
    plat_mcast_send(p, at, NULL, 0);
}

static void send_ours(uint32_t ttl)
{
    uint8_t p[128];
    int at = put_head(p, 0, 0x8400, 0, 1, 0);
    at = put_rr(p, at, T_A, 0x8001, ttl);
    plat_mcast_send(p, at, NULL, 0);
}

/* the answer to a question of this type; to is set for one that didn't come
 * from port 5353 (an ordinary DNS client: RFC 6762 6.7) */
static void answer(uint16_t type, uint16_t id, const uint8_t *to, uint16_t port)
{
    uint8_t p[192];
    int plain = to != NULL;
    int at = put_head(p, plain ? id : 0, 0x8400, plain, 1, 0);
    if (plain) {
        at = put_name(p, at);
        at = put16(p, at, type);
        at = put16(p, at, 1);
    }
    at = put_rr(p, at, type == T_AAAA ? T_NSEC : T_A, plain ? 1 : 0x8001, plain ? 10 : TTL);
    plat_mcast_send(p, at, to, port);
}

/* ---- packets in ---- */

/* the name at *at: 1 if it's ours, 0 if not, -1 if the packet is broken */
static int is_ours(const uint8_t *p, int n, int *at)
{
    char s[40];
    int k = 0, pos = *at, jumped = 0, hops = 0, fits = 1;
    for (;;) {
        if (pos >= n)
            return -1;
        int len = p[pos];
        if ((len & 0xC0) == 0xC0) {
            if (pos + 1 >= n || ++hops > 16)
                return -1;
            if (!jumped)
                *at = pos + 2;
            jumped = 1;
            pos = (len & 0x3F) << 8 | p[pos + 1];
            continue;
        }
        if (len & 0xC0)
            return -1;
        pos++;
        if (!len)
            break;
        if (pos + len > n)
            return -1;
        if (k + len + 1 >= (int)sizeof s)
            fits = 0;
        for (int i = 0; fits && i < len; i++) {
            int c = p[pos + i];
            s[k++] = (char)(c == '.' || c == 0 ? '?' : lower(c));
        }
        if (fits)
            s[k++] = '.';
        pos += len;
    }
    if (!jumped)
        *at = pos;
    if (!fits || !k)
        return 0;
    s[k - 1] = 0;
    return !strcmp(s, M.name);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static void lose_name(uint32_t now)
{
    plat_log("mdns: another machine has that name, trying another");
    if (M.tries < 200)
        M.tries++;
    set_label();
    M.state = PROBING;
    M.sent = 0;
    M.next = now + (M.tries > 10 ? 5000 : 250);
}

static void on_packet(const uint8_t *p, int n, const uint8_t from[4], uint16_t port, uint32_t now)
{
    if (n < 12 || (p[2] & 0x78))            /* not a plain query or response */
        return;
    int response = p[2] & 0x80;
    int qd = get16(p + 4), rrs = get16(p + 6) + get16(p + 8) + get16(p + 10), an = get16(p + 6);
    int at = 12, want_a = 0, want_6 = 0;
    for (int i = 0; i < qd; i++) {
        int ours = is_ours(p, n, &at);
        if (ours < 0 || at + 4 > n)
            return;
        uint16_t type = get16(p + at), cls = get16(p + at + 2) & 0x7FFF;
        at += 4;
        if (ours && (cls == 1 || cls == 255)) {
            if (type == T_A || type == T_ANY)
                want_a = 1;
            else if (type == T_AAAA)
                want_6 = 1;
        }
    }
    if (!memcmp(from, M.ip, 4))             /* our own, come back */
        return;
    for (int i = 0; i < rrs; i++) {
        int ours = is_ours(p, n, &at);
        if (ours < 0 || at + 10 > n)
            break;
        uint16_t type = get16(p + at), len = get16(p + at + 8);
        uint32_t ttl = (uint32_t)get16(p + at + 4) << 16 | get16(p + at + 6);
        at += 10;
        if (at + len > n)
            break;
        if (ours && type == T_A && len == 4) {
            int cmp = memcmp(p + at, M.ip, 4);
            if (response && cmp && ttl) {
                lose_name(now);
                return;
            }
            if (!response && i >= an && cmp > 0 && M.state == PROBING) {
                lose_name(now);             /* both ask for it at once: the higher address has it */
                return;
            }
            if (!response && i < an && !cmp && ttl >= TTL / 2)
                want_a = 0;                 /* it knows already */
        }
        at += len;
    }
    if (response || M.state != OURS)
        return;
    const uint8_t *to = port == 5353 ? NULL : from;
    if (want_a)
        answer(T_A, get16(p), to, port);
    else if (want_6)
        answer(T_AAAA, get16(p), to, port);
}

/* ---- on and off ---- */

void pw_mdns_start(const uint8_t ip[4], uint32_t now)
{
    pw_mdns_stop();
    memset(&M, 0, sizeof M);
    memcpy(M.ip, ip, 4);
    if (plat_mcast_open() != 0) {
        plat_log("mdns: no multicast, so no name");
        return;
    }
    set_label();
    M.state = PROBING;
    M.next = now;
}

void pw_mdns_stop(void)
{
    if (M.state == OFF)
        return;
    if (M.state == OURS)
        send_ours(0);
    plat_mcast_close();
    M.state = OFF;
}

const char *pw_mdns_name(void)
{
    return M.state == OURS ? M.name : "";
}

void pw_mdns_poll(uint32_t now)
{
    if (M.state == OFF)
        return;
    uint8_t p[PKT_MAX], from[4];
    uint16_t port = 0;
    for (int i = 0; i < 4 && M.state != OFF; i++) {
        int n = plat_mcast_recv(p, (int)sizeof p, from, &port);
        if (n <= 0)
            break;
        on_packet(p, n, from, port, now);
    }
    if ((int32_t)(now - M.next) < 0)
        return;
    if (M.state == PROBING) {
        if (M.sent < 3) {
            send_probe();
            M.sent++;
            M.next = now + 250;
        } else {
            char line[48];
            snprintf(line, sizeof line, "mdns: %s", M.name);
            plat_log(line);
            M.state = OURS;
            M.sent = 0;
            M.next = now;
        }
    } else if (M.sent < 2) {
        send_ours(TTL);
        M.sent++;
        M.next = now + 1000;
    }
}
