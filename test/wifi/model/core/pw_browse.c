/* See pw_browse.h. Written from RFC 6762, RFC 6763 and RFC 1035's message
 * format; the TXT keys (rp, pdl, URF) from Apple's Bonjour Printing
 * Specification. Names are kept as they are on the wire (a length and its
 * bytes, uncompressed), so a dot or a space in one is no trouble. */
#include "pw_browse.h"
#include "pw_plat.h"
#include <string.h>
#include <stdio.h>

#define T_A    1
#define T_PTR  12
#define T_TXT  16
#define T_SRV  33
#define PKT    1500
#define KNOWN_MS   120000u      /* an answer is good for this long */
#define ASK_MS     8000u        /* nobody has that name */

/* a printer, by both services: [0] _ipp, [1] _ipps */
typedef struct {
    uint8_t len;                /* of name; 0: a free place */
    char name[PW_PNAME_MAX + 1];
    uint8_t there[2], srv[2], txt[2];
    uint8_t urf, told, has_ip;
    uint8_t ip[4];
    uint16_t port[2];
    char path[2][64];
    uint8_t host[80];           /* on the wire's form */
    uint32_t seen, asked;
    uint8_t asks;
} seen_t;

static struct {
    uint8_t open, finding;
    void (*told)(const char *, uint8_t);
    uint32_t next;
    uint8_t rounds;
    int want;                   /* the place asked for, -1 none */
    uint32_t want_at, first_at;
    uint8_t want_first;
} B = { .want = -1 };
static seen_t s_seen[PW_PRINTERS];

static const uint8_t SERVICE[2][18] = { "\4_ipp\4_tcp\5local", "\5_ipps\4_tcp\5local" };
static const int SERVICE_LEN[2] = { 17, 18 };

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static int put16(uint8_t *p, int at, unsigned v) { p[at] = (uint8_t)(v >> 8); p[at + 1] = (uint8_t)v; return at + 2; }
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* The name at *at, uncompressed, into out (256 bytes): its length with the
 * last 0, or -1. */
static int name_at(const uint8_t *p, int n, int *at, uint8_t *out)
{
    int k = 0, pos = *at, jumped = 0, hops = 0;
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
        if ((len & 0xC0) || pos + 1 + len > n || k + 1 + len > 255)
            return -1;
        memcpy(out + k, p + pos, (size_t)len + 1);
        k += len + 1;
        pos += len + 1;
        if (!len)
            break;
    }
    if (!jumped)
        *at = pos;
    return k;
}
static int same(const uint8_t *a, const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++)
        if (lower(a[i]) != lower(b[i]))
            return 0;
    return 1;
}
/* the service a name (k bytes) ends with after its first label, 0 or 1, else -1 */
static int service_of(const uint8_t *nm, int k)
{
    int at = nm[0] + 1;
    for (int s = 0; s < 2; s++)
        if (nm[0] && k - at == SERVICE_LEN[s] && same(nm + at, SERVICE[s], SERVICE_LEN[s]))
            return s;
    return -1;
}
static seen_t *find(const uint8_t *label, int make, uint32_t now)
{
    seen_t *room = NULL;
    if (!label[0] || label[0] > PW_PNAME_MAX || memchr(label + 1, 0, label[0]))
        return NULL;
    for (int i = 0; i < PW_PRINTERS; i++) {
        if (s_seen[i].len == label[0] && same((const uint8_t *)s_seen[i].name, label + 1, label[0]))
            return &s_seen[i];
        if (!s_seen[i].len && !room)
            room = &s_seen[i];
    }
    if (!make)
        return NULL;
    /* full: the one not heard of for longest that can't print, or none */
    for (int i = 0; !room && i < PW_PRINTERS; i++)
        if (!s_seen[i].urf && i != B.want && pw_since(now, s_seen[i].seen) > 3000)
            room = &s_seen[i];
    if (!room)
        return NULL;
    memset(room, 0, sizeof *room);
    room->len = label[0];
    memcpy(room->name, label + 1, label[0]);
    room->seen = room->asked = now;
    return room;
}

/* ---- questions ---- */

static int put_q(uint8_t *p, int at, const seen_t *e, int s, unsigned type)
{
    if (e) {
        p[at++] = e->len;
        memcpy(p + at, e->name, e->len);
        at += e->len;
    }
    memcpy(p + at, SERVICE[s], (size_t)SERVICE_LEN[s]);
    at += SERVICE_LEN[s];
    at = put16(p, at, type);
    p[5]++;
    return put16(p, at, 1);
}
static int whole(const seen_t *e)
{
    return e->has_ip && ((e->srv[0] && e->txt[0]) || (e->srv[1] && e->txt[1]));
}
/* what isn't known yet of one printer */
static void ask_for(seen_t *e, uint32_t now, int all)
{
    uint8_t p[512];
    int at = 12;
    memset(p, 0, 12);
    for (int s = 0; s < 2; s++) {
        if (!all && !e->there[s])
            continue;
        if (!e->srv[s])
            at = put_q(p, at, e, s, T_SRV);
        if (!e->txt[s])
            at = put_q(p, at, e, s, T_TXT);
    }
    int k = 0;
    while (k < (int)sizeof e->host - 1 && e->host[k])
        k += e->host[k] + 1;
    if (!e->has_ip && k) {
        memcpy(p + at, e->host, (size_t)k + 1);
        at = put16(p, at + k + 1, T_A);
        at = put16(p, at, 1);
        p[5]++;
    }
    e->asked = now;
    e->asks++;
    if (p[5])
        plat_mcast_send(p, at, NULL, 0);
}
static void ask_all(void)
{
    uint8_t p[64];
    memset(p, 0, 12);
    int at = put_q(p, 12, NULL, 0, T_PTR);
    at = put_q(p, at, NULL, 1, T_PTR);
    plat_mcast_send(p, at, NULL, 0);
}

/* ---- answers ---- */

static int has(const uint8_t *v, int n, const char *word)
{
    int k = (int)strlen(word);
    for (int i = 0; i + k <= n; i++)
        if (same(v + i, (const uint8_t *)word, k) && (i + k == n || v[i + k] == ',') && (!i || v[i - 1] == ','))
            return 1;
    return 0;
}
static void on_txt(seen_t *e, int s, const uint8_t *d, int n)
{
    strcpy(e->path[s], "ipp/print");
    e->txt[s] = 1;
    for (int at = 0; at < n;) {
        int k = d[at++];
        if (at + k > n)
            break;
        const uint8_t *t = d + at;
        if (k > 3 && same(t, (const uint8_t *)"rp=", 3) && k - 3 < (int)sizeof e->path[s]) {
            int ok = 1, from = t[3] == '/' ? 4 : 3;
            for (int i = from; i < k; i++)
                ok &= t[i] > ' ' && t[i] < 127;
            if (ok) {
                memcpy(e->path[s], t + from, (size_t)(k - from));
                e->path[s][k - from] = 0;
            }
        } else if (k > 4 && same(t, (const uint8_t *)"URF=", 4)) {
            if (!(k == 8 && same(t + 4, (const uint8_t *)"none", 4)))
                e->urf = 1;
        } else if (k > 4 && same(t, (const uint8_t *)"pdl=", 4) && has(t + 4, k - 4, "image/urf")) {
            e->urf = 1;
        }
        at += k;
    }
}
static void on_packet(const uint8_t *p, int n, uint32_t now)
{
    static uint8_t nm[256], to[256];
    if (n < 12 || !(p[2] & 0x80) || (p[2] & 0x78))      /* responses only */
        return;
    /* the names' addresses (A) after what says whose they are */
    for (int pass = 0; pass < 2; pass++) {
        int at = 12, qd = get16(p + 4), rrs = get16(p + 6) + get16(p + 8) + get16(p + 10);
        while (qd-- > 0) {
            if (name_at(p, n, &at, nm) < 0 || at + 4 > n)
                return;
            at += 4;
        }
        while (rrs-- > 0) {
            int k = name_at(p, n, &at, nm);
            if (k < 0 || at + 10 > n)
                return;
            unsigned type = get16(p + at), len = get16(p + at + 8);
            int gone = !get16(p + at + 4) && !get16(p + at + 6);
            at += 10;
            if (at + (int)len > n)
                return;
            int d = at;
            at += (int)len;
            if (pass) {
                if (type != T_A || len != 4 || gone)
                    continue;
                for (int i = 0; i < PW_PRINTERS; i++) {
                    seen_t *e = &s_seen[i];
                    if (e->len && e->host[0] && k <= (int)sizeof e->host && same(e->host, nm, k) &&
                        (!e->has_ip || p[d] != 169)) {      /* (not the one it gave itself, if there's another) */
                        memcpy(e->ip, p + d, 4);
                        e->has_ip = 1;
                        e->seen = now;
                    }
                }
                continue;
            }
            if (type == T_PTR) {
                int m = name_at(p, n, &d, to), s = m < 0 ? -1 : service_of(to, m);
                if (s < 0 || k != SERVICE_LEN[s] || !same(nm, SERVICE[s], k))
                    continue;
                seen_t *e = find(to, !gone && B.finding, now);
                if (e)
                    e->there[s] = (uint8_t)!gone;
            } else if (type == T_SRV || type == T_TXT) {
                int s = service_of(nm, k);
                seen_t *e = s < 0 ? NULL : find(nm, 0, now);
                if (!e)
                    continue;
                e->seen = now;
                if (gone) {
                    e->there[s] = e->srv[s] = 0;
                    continue;
                }
                e->there[s] = 1;
                if (type == T_TXT) {
                    on_txt(e, s, p + d, (int)len);
                } else if (len > 6) {
                    int port = get16(p + d + 4), from = d + 6, m = name_at(p, n, &from, to);
                    if (m <= 1 || m > (int)sizeof e->host || !port)
                        continue;
                    if (!e->host[0] || !same(e->host, to, m)) {
                        memcpy(e->host, to, (size_t)m);
                        e->has_ip = 0;
                    }
                    e->port[s] = (uint16_t)port;
                    e->srv[s] = 1;
                }
            }
        }
    }
}

/* ---- on and off ---- */

static int up(void)
{
    if (!B.open && plat_mcast_open() != 0) {
        plat_log("print: no multicast, so no printers");
        return -1;
    }
    B.open = 1;
    return 0;
}
static void down(void)
{
    if (B.open && !B.finding && B.want < 0) {
        plat_mcast_close();
        B.open = 0;
    }
}
int pw_browse_find(void (*told)(const char *, uint8_t), uint32_t now)
{
    if (up())
        return -1;
    B.told = told;
    B.finding = 1;
    B.rounds = 0;
    B.next = now;
    for (int i = 0; i < PW_PRINTERS; i++)
        s_seen[i].told = s_seen[i].asks = 0;
    return 0;
}
void pw_browse_find_stop(void) { B.finding = 0; down(); }
int pw_browse_finding(void) { return B.finding; }

int pw_browse_ask(const char *name, int fresh, uint32_t now)
{
    uint8_t l[PW_PNAME_MAX + 2];
    size_t n = strlen(name);
    if (!n || n > PW_PNAME_MAX || up())
        return -1;
    l[0] = (uint8_t)n;
    memcpy(l + 1, name, n + 1);
    seen_t *e = find(l, 1, now);
    if (!e) {                       /* no place: the first one goes */
        s_seen[0].len = 0;
        e = find(l, 1, now);
    }
    B.want = (int)(e - s_seen);
    B.want_at = now;
    B.want_first = 0;
    e->asks = 0;
    if (fresh || pw_since(now, e->seen) > KNOWN_MS) {
        memset(e->srv, 0, 2);
        memset(e->txt, 0, 2);
        e->has_ip = 0;
    }
    if (!whole(e))
        ask_for(e, now, 1);
    return 0;
}
int pw_browse_got(pw_printer_t *p, uint32_t now)
{
    if (B.want < 0)
        return -1;
    seen_t *e = &s_seen[B.want];
    if (whole(e)) {
        if (!B.want_first) {
            B.want_first = 1;
            B.first_at = now;
        }
        /* with only ipps so far, half a second more for its ipp */
        if (!(e->srv[0] && e->txt[0]) && pw_since(now, B.first_at) < 500)
            return 0;
        memset(p, 0, sizeof *p);
        memcpy(p->name, e->name, e->len);
        memcpy(p->ip, e->ip, 4);
        for (int s = 0; s < 2; s++)
            if (e->srv[s] && e->txt[s]) {
                p->port[s] = e->port[s];
                strcpy(p->path[s], e->path[s]);
            }
        size_t k = 0;               /* the host, with dots, for the request */
        for (int at = 0; e->host[at];) {
            int len = e->host[at++];
            if (k + (size_t)len + 2 > sizeof p->host)
                break;
            if (k)
                p->host[k++] = '.';
            for (int i = 0; i < len; i++, at++)
                p->host[k++] = (char)(e->host[at] > ' ' && e->host[at] < 127 ? e->host[at] : '-');
        }
        return 1;
    }
    return pw_since(now, B.want_at) < ASK_MS ? 0 : -1;
}
void pw_browse_ask_stop(void) { B.want = -1; down(); }

void pw_browse_off(void)
{
    if (B.open)
        plat_mcast_close();
    memset(&B, 0, sizeof B);
    B.want = -1;
    memset(s_seen, 0, sizeof s_seen);
}

void pw_browse_poll(uint32_t now)
{
    static uint8_t p[PKT];
    uint8_t from[4];
    uint16_t port = 0;
    if (!B.open)
        return;
    for (int i = 0; i < 4; i++) {
        int n = plat_mcast_recv(p, (int)sizeof p, from, &port);
        if (n <= 0)
            break;
        if (port == 5353)
            on_packet(p, n, now);
    }
    if (B.finding && (int32_t)(now - B.next) >= 0) {
        ask_all();                  /* at 0, 1, 3, 7, 15 s ... a minute apart at last */
        B.next = now + (1000u << (B.rounds < 6 ? B.rounds : 6));
        if (B.rounds < 6)
            B.rounds++;
    }
    for (int i = 0; i < PW_PRINTERS; i++) {
        seen_t *e = &s_seen[i];
        if (!e->len)
            continue;
        if (!whole(e) && (i == B.want || (B.finding && (e->there[0] || e->there[1]))) && e->asks < 6 &&
            pw_since(now, e->asked) >= (e->asks ? 400u << e->asks : 300u))
            ask_for(e, now, i == B.want);
        uint8_t ways = (uint8_t)((e->srv[0] && e->there[0] ? PW_PP_IPP : 0) | (e->srv[1] && e->there[1] ? PW_PP_IPPS : 0));
        if (B.finding && whole(e) && e->urf && ways && ways != e->told) {
            e->told = ways;
            B.told(e->name, ways);
        }
    }
}
