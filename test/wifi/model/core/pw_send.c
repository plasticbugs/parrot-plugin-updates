/* Transmit Files' page (PROTOCOL.md "Send"): a small web server on the home
 * network, on only while the cart asks for it. A browser that has typed
 * the code on the TV may ask the cart things (POST /api/ask), hand it parts
 * of files (PUT /api/part) and be handed some (POST /api/get). What may be
 * read or written, and where, is the cart's to say: the adapter passes text and bytes along and knows nothing
 * of folders or files.
 *
 * What keeps others out: it listens only between SEND START and SEND STOP
 * (or the cart gone quiet); a new 4-digit code each time, a few wrong tries
 * and it's another, a few of those and it's locked until the cart asks
 * again; then a random key, in a header that another web site's page can't
 * send without asking (and OPTIONS, the asking, is refused); the Host must
 * be this adapter's address or name, so a name pointed here by somebody
 * else (DNS rebinding) gets nothing; and an Origin, if there is one, must be
 * this page's. It is plain HTTP: someone already on the same network who
 * listens in could read what is sent. */
#include "pw.h"
#include "pw_int.h"
#include "pw_mdns.h"
#include "pw_plat.h"
#include <string.h>
#include <stdio.h>

#define HEAD_MAX      2048u         /* a request's line and headers */
#define IN_MAX        (HEAD_MAX + PW_SEND_TEXT_MAX)
#define OUT_MAX       1500u         /* an answer's head, and a cart's answer */
#define HEAD_MS       8000u         /* a request's head must be whole by then */
#define IDLE_MS       20000u        /* a body, or an answer, that stopped moving */
#define SPARE_MS      30000u        /* a connection between requests */
#define TURN_MS       45000u        /* waiting for another browser's part */
#define CART_MS       25000u        /* the cart's answer */
#define KEYS          4             /* browsers with a key at once */

enum { C_FREE, C_HEAD, C_BODY, C_TURN, C_STREAM, C_ANSWER, C_DRAIN, C_SENDING, C_GIVE };
enum { K_OPEN, K_ASK, K_PART, K_GET };

typedef struct {
    uint8_t state, kind, who, keep;
    uint16_t in_len, out_len, out_off;
    uint32_t began, last;           /* this state's start; when bytes last moved */
    uint32_t body_left;             /* of the request, not yet taken */
    uint32_t offset, crc, length;   /* a part's */
    const char *more;               /* after out: the page, or the card's text */
    uint32_t more_len, more_off;
    char in[IN_MAX + 1];
    char out[OUT_MAX];
} conn_t;

/* the connections and the card's text, in the memory setup's page has when
 * it is on */
typedef struct {
    conn_t conn[PLAT_SRV_MAX];
    char info[PW_SEND_INFO_MAX];
} mem_t;
static mem_t *mem(void)
{
    void *p = pw_web_mem;       /* (only ever seen as this, or as setup's, never as the array it is) */
    return p;
}
/* the part of a file on its way to a browser: what the cart has sent of it
 * and the browser's connection hasn't taken yet */
static struct {
    uint32_t left;                  /* bytes the cart has still to send */
    uint32_t in, out;               /* counted since the part began */
    uint32_t told;                  /* of out, what the cart knows of */
    uint8_t buf[PW_SEND_WINDOW];
} G;
#define MEM (mem())
#define C (MEM->conn)
#define info (MEM->info)
typedef char send_fits[sizeof(mem_t) <= PW_WEB_MEM ? 1 : -1];

static struct {
    uint8_t on, phase;
    uint8_t tries, codes;           /* wrong ones left; codes left */
    uint8_t power_was;
    char code[5];
    uint8_t ip[4];
    char host[32];                  /* the address a browser uses */
    char name_said[24];             /* the .local name as last told */
    uint32_t heard;                 /* the cart, last */
    uint32_t bytes_at;
    /* the one request the cart has now */
    uint8_t busy, id, turn;
    int conn;                       /* its connection, -1 once that's gone */
    uint32_t asked, unacked;
    /* the browsers with a key */
    struct { char key[33]; uint32_t seen; } keys[KEYS];
    uint16_t info_len, info_want;
} U;

int pw_send_on(void)
{
    return U.on;
}

int pw_send_moving(uint32_t now)
{
    return U.on && U.bytes_at && pw_since(now, U.bytes_at) < 250;
}

void pw_send_heard(uint32_t now)
{
    U.heard = now;
}

/* ------------------------------------------------------------------ */
/* the cart's side */

static int browsers_in(void)
{
    int n = 0;
    for (int i = 0; i < KEYS; i++)
        n += U.keys[i].key[0] != 0;
    return n;
}

/* phase, browsers in, wrong tries left, then the code, the address and the
 * name as strings */
static uint16_t state_block(uint8_t *p)
{
    uint16_t k = 0;
    p[k++] = U.on ? U.phase : PW_SP_OFF;
    p[k++] = (uint8_t)browsers_in();
    p[k++] = U.tries;
    const char *s[3] = { U.on && U.phase != PW_SP_LOCKED ? U.code : "", U.on ? U.host : "", U.on ? pw_mdns_name() : "" };
    for (int i = 0; i < 3; i++) {
        size_t n = strlen(s[i]);
        p[k++] = (uint8_t)n;
        memcpy(p + k, s[i], n);
        k = (uint16_t)(k + n);
    }
    return k;
}

static void report(void)
{
    uint8_t p[80];
    uint16_t n = state_block(p);
    pw_send_frame(PW_EV_SEND, 0, p, n);
    static const char *const names[] = { "off", "waiting", "the page is open", "a wrong code", "locked", "a browser is in" };
    char line[80];
    snprintf(line, sizeof line, "send: %s, %d in", names[p[0]], p[1]);
    plat_log(line);
}

static void set_phase(uint8_t ph)
{
    if (U.phase == ph && ph != PW_SP_WRONG)
        return;
    U.phase = ph;
    report();
}

static void new_code(void)
{
    uint8_t r[2];
    unsigned v;
    do {                                    /* each of the 10,000 as likely */
        plat_random(r, 2);
        v = (unsigned)r[0] << 8 | r[1];
    } while (v >= 60000);
    snprintf(U.code, sizeof U.code, "%04u", v % 10000);
    U.tries = PW_SEND_TRIES;
}

static void conn_drop(int i)
{
    if (C[i].state != C_FREE)
        plat_srv_close(i);
    if (U.busy && U.conn == i)
        U.conn = -1;
    memset(&C[i], 0, sizeof C[i]);          /* (a code or a key was in it) */
}

void pw_send_off(const char *why)
{
    if (!U.on)
        return;
    for (int i = 0; i < PLAT_SRV_MAX; i++)
        conn_drop(i);
    plat_web_stop();
    pw_mdns_stop();
    if (U.power_was)
        pw_power_save(1);
    memset(&U, 0, sizeof U);
    char line[64];
    snprintf(line, sizeof line, "send: stopped%s%s", why ? ", " : "", why ? why : "");
    plat_log(line);
}

static void start(uint8_t tag)
{
    uint32_t now = plat_ms();
    uint8_t result = PW_SD_OK;
    pw_status_t st;
    pw_status_peek(&st);
    if (plat_radio_missing())
        result = PW_SD_NO_RADIO;
    else if (st.state != PW_ST_ONLINE)
        result = PW_SD_NOT_ONLINE;
    if (result == PW_SD_OK && !U.on) {
        memset(&U, 0, sizeof U);
        memcpy(U.ip, st.ip, 4);
        if (plat_web_start() != 0) {
            plat_log("send: can't listen");
            result = PW_SD_FAILED;
        } else {
            memset(MEM, 0, sizeof(mem_t));
            U.on = 1;
            plat_web_host(U.ip, U.host, (int)sizeof U.host);
            /* the radio dozes between beacons with power save on: slow, and
             * it misses multicast */
            U.power_was = (uint8_t)pw_power_save_on();
            if (U.power_was)
                pw_power_save(0);
            pw_mdns_start(U.ip, now);
            plat_log("send: started");
        }
    }
    if (result == PW_SD_OK) {               /* a new code, and whoever was in is out */
        new_code();
        U.codes = PW_SEND_CODES - 1;
        memset(U.keys, 0, sizeof U.keys);
        U.phase = PW_SP_WAITING;
        U.heard = now;
    }
    uint8_t p[81];
    p[0] = result;
    uint16_t n = (uint16_t)(1 + state_block(p + 1));
    pw_send_frame(PW_R_SEND_START, tag, p, n);
}

static void answered(const uint8_t *p, uint16_t n);
static void file_start(uint32_t length);
static void file_data(const uint8_t *p, uint32_t n);
static void took(uint32_t n);

void pw_send_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    uint8_t zero = 0;
    switch (type) {
    case PW_T_SEND_START:
        if (n)
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
        else if (pw_busy_for_send())
            pw_send_error(tag, PW_ERR_BUSY, type);
        else
            start(tag);
        break;
    case PW_T_SEND_STOP:
        if (n) {
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
            break;
        }
        pw_send_off("asked to");
        pw_send_frame(PW_R_SEND_STOP, tag, &zero, 1);
        break;
    case PW_T_SEND_INFO: {
        /* whole length, this piece's place, its bytes; from place 0 on, in
         * order. A browser never gets half of one. */
        unsigned want = n >= 4 ? (unsigned)(p[0] | p[1] << 8) : 0, at = n >= 4 ? (unsigned)(p[2] | p[3] << 8) : 0;
        if (n < 4 || want > PW_SEND_INFO_MAX || at + (n - 4u) > want || (at && (at != U.info_len || want != U.info_want))) {
            pw_send_error(tag, PW_ERR_PAYLOAD, type);
            break;
        }
        for (int i = 0; i < PLAT_SRV_MAX; i++)
            if (C[i].more == info)
                conn_drop(i);               /* it was on its way out: that browser asks again */
        U.info_want = (uint16_t)want;
        memcpy(info + at, p + 4, n - 4u);
        U.info_len = (uint16_t)(at + n - 4u);
        pw_send_frame(PW_R_SEND_INFO, tag, &zero, 1);
        break;
    }
    case PW_T_SEND_ANSWER:                  /* no reply, and a late one is for nobody */
        if (U.on && U.busy && tag == U.id && n <= PW_SEND_TEXT_MAX)
            answered(p, n);
        break;
    case PW_T_SEND_ACK:
        if (U.on && U.busy && tag == U.id && n == 4) {
            uint32_t k = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
            U.unacked -= k > U.unacked ? U.unacked : k;
            U.asked = plat_ms();
        }
        break;
    case PW_T_SEND_FILE:                    /* how long; no reply */
        if (U.on && U.busy && tag == U.id && n == 4)
            file_start(p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
        break;
    case PW_T_SEND_DATA:
        if (U.on && U.busy && tag == U.id && n)
            file_data(p, n);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* answers to a browser */

static const char *status_words(int status)
{
    switch (status) {
    case 200: return "200 OK";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 411: return "411 Length Required";
    case 413: return "413 Content Too Large";
    case 431: return "431 Request Header Fields Too Large";
    case 503: return "503 Service Unavailable";
    default: return "504 Gateway Timeout";
    }
}

/* the head, then body in out (or more, which stays where it is); what is
 * left of the request's own body goes first */
enum { TEXT, PAGE, BYTES };
static void respond(conn_t *c, int status, const char *body, size_t n, const char *more, uint32_t more_len, int page)
{
    uint32_t now = plat_ms();
    int k = snprintf(c->out, OUT_MAX,
                     "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\n"
                     "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
                     "Cross-Origin-Resource-Policy: same-origin\r\nContent-Security-Policy: %s\r\nConnection: %s\r\n\r\n",
                     status_words(status), page == BYTES ? "application/octet-stream" : page ? "text/html; charset=utf-8" : "text/plain; charset=utf-8", (unsigned long)(n + more_len),
                     page == PAGE ? pw_page_csp : "default-src 'none'; frame-ancestors 'none'", c->keep ? "keep-alive" : "close");
    if (k < 0 || (size_t)k + n > OUT_MAX) {
        k = 0;                              /* (can't be: the texts are ours) */
        n = more_len = 0;
        c->keep = 0;
    }
    memcpy(c->out + k, body, n);
    c->out_len = (uint16_t)((size_t)k + n);
    c->out_off = 0;
    c->more = more;
    c->more_len = more_len;
    c->more_off = 0;
    c->began = c->last = now;
    if (c->body_left > 2 * PW_SEND_PART_MAX) {
        c->keep = 0;                        /* nobody waits for all that */
        c->body_left = 0;
    }
    c->state = c->body_left ? C_DRAIN : C_SENDING;
}

static void say(conn_t *c, int status, const char *text)
{
    respond(c, status, text, strlen(text), NULL, 0, 0);
}

/* the cart's answer for the request it has */
static void answered(const uint8_t *p, uint16_t n)
{
    U.busy = 0;
    if (U.conn >= 0) {
        conn_t *c = &C[U.conn];
        if (c->state == C_GIVE) {           /* in the middle of a file: the card failed. Cut short, the browser asks again */
            conn_drop(U.conn);
            return;
        }
        respond(c, 200, (const char *)p, n, NULL, 0, 0);
    }
}

/* tell the cart how much of its part a browser has, or that it's nobody's */
static void took(uint32_t n)
{
    uint8_t p[4] = { (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24) };
    pw_send_frame(PW_EV_SEND_TOOK, U.id, p, 4);
}

static void file_start(uint32_t length)
{
    conn_t *c = U.conn >= 0 ? &C[U.conn] : NULL;
    U.asked = plat_ms();
    if (!c || c->kind != K_GET || c->state != C_ANSWER || !length || length > PW_SEND_PART_MAX) {
        took(PW_SEND_GONE);
        U.busy = 0;
        if (c)
            conn_drop(U.conn);
        return;
    }
    respond(c, 200, "", 0, "", length, BYTES);
    c->more_len = 0;                        /* (it comes through G instead) */
    c->state = C_GIVE;
    G.left = length;
    G.in = G.out = G.told = 0;
}

static void file_data(const uint8_t *p, uint32_t n)
{
    if (U.conn < 0 || C[U.conn].state != C_GIVE || n > G.left || n > sizeof G.buf - (G.in - G.out)) {
        took(PW_SEND_GONE);
        U.busy = 0;
        if (U.conn >= 0)
            conn_drop(U.conn);
        return;
    }
    for (uint32_t k = 0; k < n; ) {
        uint32_t at = (G.in + k) % sizeof G.buf, m = sizeof G.buf - at;
        if (m > n - k)
            m = n - k;
        memcpy(G.buf + at, p + k, m);
        k += m;
    }
    G.in += n;
    G.left -= n;
    U.asked = U.bytes_at = plat_ms();
}

/* the cart's request ends without its answer */
static void give_up(int cut)
{
    uint8_t whole = 0;
    if (cut)
        pw_send_frame(PW_EV_PART_END, U.id, &whole, 1);
    U.busy = 0;
}

/* ------------------------------------------------------------------ */
/* a request's head */

static int lower(int ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch;
}

/* a header's value: its length, -1 if it isn't there, -2 if it is there
 * twice or doesn't fit (what can't be told apart isn't trusted) */
static int header(const char *head, const char *name, char *out, size_t max)
{
    size_t nl = strlen(name);
    int found = -1;
    out[0] = 0;
    for (const char *s = strstr(head, "\r\n"); s; s = strstr(s + 2, "\r\n")) {
        const char *h = s + 2;
        size_t i = 0;
        while (i < nl && h[i] && lower(h[i]) == name[i])
            i++;
        if (i < nl || h[i] != ':')
            continue;
        if (found != -1)
            return -2;
        h += nl + 1;
        while (*h == ' ' || *h == '\t')
            h++;
        size_t k = 0;
        while (h[k] && h[k] != '\r') {
            if (k + 1 >= max) {
                out[0] = 0;
                return -2;
            }
            out[k] = h[k];
            k++;
        }
        while (k && (out[k - 1] == ' ' || out[k - 1] == '\t'))
            k--;
        out[k] = 0;
        found = (int)k;
    }
    return found;
}

static int same(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b))
        a++, b++;
    return !*a && !*b;
}

/* the Host names this adapter: its address, or its .local name */
static int our_host(char *h)
{
    size_t n = strlen(h);
    if (same(h, U.host))
        return 1;
    if (n > 3 && !strcmp(h + n - 3, ":80"))
        h[n -= 3] = 0;
    if (same(h, U.host))
        return 1;
    if (n && h[n - 1] == '.')
        h[--n] = 0;
    return pw_mdns_name()[0] && same(h, pw_mdns_name());
}

/* a number of only these digits, at most max; its end in *end. -1: none */
static int number(const char *s, int base, uint32_t max, uint32_t *v, const char **end)
{
    uint64_t x = 0;
    int k = 0;
    for (;; s++, k++) {
        int ch = lower(*s);
        int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : 99;
        if (d >= base)
            break;
        x = x * (unsigned)base + (unsigned)d;
        if (x > max)
            return -1;
    }
    *v = (uint32_t)x;
    *end = s;
    return k ? 0 : -1;
}

static int key_of(const char *key, uint32_t now)
{
    if (strlen(key) != 32)
        return -1;
    int who = -1;
    for (int i = 0; i < KEYS; i++) {
        unsigned diff = 0;
        for (int k = 0; k < 32; k++)
            diff |= (unsigned)(key[k] ^ U.keys[i].key[k]);
        if (!diff)
            who = i;
    }
    if (who >= 0)
        U.keys[who].seen = now;
    return who;
}

/* The head is whole at in, n bytes with its blank line: what to do. */
static void on_head(conn_t *c, size_t n, uint32_t now)
{
    char method[8], path[48], host[64], value[80];
    const char *h = c->in, *s = h, *end;
    c->in[n - 2] = 0;                       /* the head alone, its last \r\n kept */
    c->keep = 1;
    c->body_left = 0;
    size_t k = 0;
    while (*s && *s != ' ' && *s != '\r' && k + 1 < sizeof method)
        method[k++] = *s++;
    method[k] = 0;
    int bad = *s != ' ';
    k = 0;
    while (*s == ' ')
        s++;
    while (*s && *s != ' ' && *s != '\r' && k + 1 < sizeof path)
        path[k++] = *s++;
    path[k] = 0;
    int long_path = *s != ' ' && *s != '\r' && *s != 0;
    const char *eol = strstr(h, "\r\n");
    if (bad || !eol || eol - h < 9 || memcmp(eol - 9, " HTTP/1.", 8)) {
        c->keep = 0;
        say(c, 400, "bad");
        return;
    }
    if (eol[-1] == '0')
        c->keep = 0;
    if (header(h, "connection", value, sizeof value) > 0 && same(value, "close"))
        c->keep = 0;
    /* its body: how long, exactly */
    uint32_t length = 0;
    int cl = header(h, "content-length", value, sizeof value);
    if (cl == -2 || cl == 0 || (cl > 0 && (number(value, 10, 0xFFFFFFFFu, &length, &end) || *end))) {
        c->keep = 0;
        say(c, 400, "bad");
        return;
    }
    if (header(h, "transfer-encoding", value, sizeof value) != -1) {
        c->keep = 0;                        /* where it ends isn't known here */
        say(c, 411, "bad");
        return;
    }
    c->body_left = length;
    /* who is asking, and from where */
    if (header(h, "host", host, sizeof host) <= 0 || !our_host(host)) {
        c->keep = 0;
        say(c, 403, "host");
        return;
    }
    int o = header(h, "origin", value, sizeof value);
    if (o != -1 && (o == -2 || strncmp(value, "http://", 7) || !our_host(value + 7))) {
        c->keep = 0;
        say(c, 403, "origin");
        return;
    }
    int get = !strcmp(method, "GET"), head = !strcmp(method, "HEAD");
    if (long_path) {
        say(c, 404, "none");
        return;
    }
    if (get && !strcmp(path, "/")) {
        if (length) {
            c->keep = 0;
            say(c, 400, "bad");
            return;
        }
        if (U.phase == PW_SP_WAITING)
            set_phase(PW_SP_PAGE);
        respond(c, 200, "", 0, pw_page, pw_page_len, 1);
        return;
    }
    if (head) {
        c->keep = 0;
        say(c, 405, "");
        return;
    }
    if (strncmp(path, "/api/", 5)) {
        say(c, get ? 404 : 405, "none");
        return;
    }
    if (header(h, "sec-fetch-site", value, sizeof value) != -1 && strcmp(value, "same-origin")) {
        c->keep = 0;
        say(c, 403, "origin");
        return;
    }
    const char *api = path + 5;
    /* the header only this page sends; its value is the key, once there is one */
    if (header(h, "x-parrot-key", value, sizeof value) == -1) {
        say(c, 403, "key");
        return;
    }
    if (!strcmp(method, "POST") && !strcmp(api, "open")) {
        if (cl == -1 || length > 16) {
            say(c, 400, "bad");
            return;
        }
        c->kind = K_OPEN;
        c->state = C_BODY;
        return;
    }
    int who = key_of(value, now);
    if (who < 0) {
        say(c, 401, "key");
        return;
    }
    c->who = (uint8_t)(who + 1);
    if (get && !strcmp(api, "card")) {
        if (!U.info_len || U.info_len != U.info_want)
            say(c, 503, "wait");
        else
            respond(c, 200, "", 0, info, U.info_len, 0);
        return;
    }
    int file = !strcmp(api, "get");         /* an ask that a part of a file may answer */
    if (!strcmp(method, "POST") && (file || !strcmp(api, "ask"))) {
        if (cl == -1 || !length || length > PW_SEND_TEXT_MAX) {
            say(c, 413, "bad");
            return;
        }
        c->kind = file ? K_GET : K_ASK;
        c->length = length;
        c->state = C_BODY;
        return;
    }
    if (!strcmp(method, "PUT") && !strncmp(api, "part/", 5)) {      /* part/OFFSET/CRC32 */
        if (number(api + 5, 10, 0xFFFFFFFFu, &c->offset, &end) || *end != '/' ||
            number(end + 1, 16, 0xFFFFFFFFu, &c->crc, &end) || *end || cl == -1 || !length) {
            say(c, 400, "bad");
            return;
        }
        if (length > PW_SEND_PART_MAX) {
            say(c, 413, "bad");
            return;
        }
        /* one part on its way and one waiting, whose first bytes sit in
         * the network's buffers: a third would fill those up */
        int parts = 0;
        for (int i = 0; i < PLAT_SRV_MAX; i++)
            parts += C[i].kind == K_PART && (C[i].state == C_TURN || C[i].state == C_STREAM);
        if (parts >= 2) {
            say(c, 503, "busy");
            return;
        }
        c->kind = K_PART;
        c->length = length;
        c->state = C_TURN;
        return;
    }
    say(c, 404, "none");
}

/* the code typed at the page */
static void on_open(conn_t *c, const char *code, size_t n, uint32_t now)
{
    if (U.phase == PW_SP_LOCKED) {
        say(c, 403, "locked");
        return;
    }
    if (n != 4 || memcmp(code, U.code, 4)) {
        if (--U.tries == 0) {
            if (U.codes == 0) {
                set_phase(PW_SP_LOCKED);
                say(c, 403, "locked");
                return;
            }
            U.codes--;
            new_code();
            set_phase(PW_SP_WRONG);
            say(c, 403, "new");
            return;
        }
        set_phase(PW_SP_WRONG);
        say(c, 403, "wrong");
        return;
    }
    int k = 0;
    for (int i = 0; i < KEYS; i++) {        /* a free place, or whoever has been quiet the longest */
        if (!U.keys[i].key[0]) {
            k = i;
            break;
        }
        if (pw_since(now, U.keys[i].seen) > pw_since(now, U.keys[k].seen))
            k = i;
    }
    uint8_t r[16];
    char text[40] = "ok\n";
    plat_random(r, 16);
    for (int i = 0; i < 16; i++)
        snprintf(U.keys[k].key + 2 * i, 3, "%02x", r[i]);
    U.keys[k].seen = now;
    memcpy(text + 3, U.keys[k].key, 33);
    U.tries = PW_SEND_TRIES;
    U.phase = PW_SP_IN;
    report();
    say(c, 200, text);
}

/* ------------------------------------------------------------------ */
/* the connections */

/* bytes of the request's body: from in first, then the connection */
static int body_read(conn_t *c, int id, uint8_t *buf, uint32_t max)
{
    if (max > c->body_left)
        max = c->body_left;
    int n;
    if (c->in_len) {
        n = c->in_len < max ? c->in_len : (int)max;
        memcpy(buf, c->in, (size_t)n);
        memmove(c->in, c->in + n, c->in_len - (size_t)n);
        c->in_len = (uint16_t)(c->in_len - n);
    } else {
        n = plat_srv_read(id, buf, (int)max);
    }
    if (n > 0)
        c->body_left -= (uint32_t)n;
    return n;
}

static void next_id(int conn, uint32_t now)
{
    if (++U.id == 0)
        U.id = 1;
    U.busy = 1;
    U.conn = conn;
    U.asked = now;
    U.unacked = 0;
}

/* One step for one connection; 1 if it moved and may again. */
static int step(int id, uint32_t now)
{
    static uint8_t buf[PW_MAX_PAYLOAD];
    conn_t *c = &C[id];
    int n;
    switch (c->state) {
    case C_HEAD: {
        c->in[c->in_len] = 0;
        char *e = strstr(c->in, "\r\n\r\n");
        if (!e) {
            if (c->in_len >= HEAD_MAX || memchr(c->in, 0, c->in_len)) {
                c->keep = 0;
                say(c, c->in_len >= HEAD_MAX ? 431 : 400, "bad");
                return 1;
            }
            n = plat_srv_read(id, (uint8_t *)c->in + c->in_len, (int)(HEAD_MAX - c->in_len));
            if (n == PLAT_EOF || n == PLAT_ERR) {
                conn_drop(id);
                return 0;
            }
            if (n > 0) {
                if (!c->in_len)
                    c->began = now;
                c->in_len = (uint16_t)(c->in_len + n);
                c->last = now;
                return 1;
            }
            if (c->in_len ? pw_since(now, c->began) >= HEAD_MS : pw_since(now, c->last) >= SPARE_MS)
                conn_drop(id);
            return 0;
        }
        size_t head = (size_t)(e + 4 - c->in);
        if (memchr(c->in, 0, head)) {
            c->keep = 0;
            say(c, 400, "bad");
            return 1;
        }
        c->began = c->last = now;
        on_head(c, head, now);
        memmove(c->in, c->in + head, c->in_len - head);     /* its body's first bytes */
        c->in_len = (uint16_t)(c->in_len - head);
        return 1;
    }
    case C_BODY: {                              /* a short one, all of it into in */
        uint32_t want = c->body_left;
        if (c->in_len < want) {
            n = plat_srv_read(id, (uint8_t *)c->in + c->in_len, (int)(want - c->in_len));
            if (n == PLAT_EOF || n == PLAT_ERR) {
                conn_drop(id);
                return 0;
            }
            if (n > 0) {
                c->in_len = (uint16_t)(c->in_len + n);
                c->last = now;
                return 1;
            }
            if (pw_since(now, c->last) >= HEAD_MS)
                conn_drop(id);
            return 0;
        }
        if (c->kind == K_OPEN) {
            char code[16];
            memcpy(code, c->in, want);
            c->in_len = (uint16_t)(c->in_len - want);
            memmove(c->in, c->in + want, c->in_len);
            c->body_left = 0;
            on_open(c, code, want, now);
        } else {
            c->state = C_TURN;
            c->began = now;
        }
        return 1;
    }
    case C_TURN:                                /* (pw_send_poll gives the turn) */
        if (pw_since(now, c->began) >= TURN_MS)
            say(c, 503, "busy");
        return 0;
    case C_STREAM: {
        uint32_t max = PW_SEND_WINDOW - U.unacked, room = (uint32_t)pw_out_room();
        if (max > PW_MAX_PAYLOAD)
            max = PW_MAX_PAYLOAD;
        /* whole frames only: a trickle of small ones is slower */
        if (max < PW_MAX_PAYLOAD && max < c->body_left)
            max = 0;
        if (room < max)
            max = 0;
        if (!max) {
            if (pw_since(now, U.asked) >= CART_MS) {
                give_up(1);
                say(c, 504, "cart");
            }
            return 0;
        }
        n = body_read(c, id, buf, max);
        if (n < 0 || (n == 0 && pw_since(now, c->last) >= IDLE_MS)) {
            give_up(1);
            conn_drop(id);
            return 0;
        }
        if (!n)
            return 0;
        c->last = U.bytes_at = now;
        pw_send_frame(PW_EV_PART_DATA, U.id, buf, (uint16_t)n);
        U.unacked += (uint32_t)n;
        if (!c->body_left) {
            uint8_t whole = 1;
            pw_send_frame(PW_EV_PART_END, U.id, &whole, 1);
            c->state = C_ANSWER;
            U.asked = now;
        }
        return 1;
    }
    case C_GIVE:
        for (;;) {
            int first = c->out_off < c->out_len;
            uint32_t at = G.out % sizeof G.buf, len = first ? (uint32_t)(c->out_len - c->out_off) : G.in - G.out;
            if (!first && len > sizeof G.buf - at)
                len = sizeof G.buf - at;
            if (!len)
                break;
            n = plat_srv_write(id, first ? (const uint8_t *)c->out + c->out_off : G.buf + at, (int)len);
            if (n == PLAT_ERR || (n <= 0 && pw_since(now, c->last) >= IDLE_MS)) {
                took(PW_SEND_GONE);
                U.busy = 0;
                conn_drop(id);
                return 0;
            }
            if (n <= 0)
                break;
            if (first)
                c->out_off = (uint16_t)(c->out_off + n);
            else
                G.out += (uint32_t)n;
            c->last = now;
        }
        if (G.out - G.told >= 1024 || (G.out != G.told && G.out == G.in)) {
            took(G.out - G.told);
            G.told = G.out;
            U.asked = now;                      /* (it may have waited for this) */
        }
        if (!G.left && G.out == G.in && c->out_off == c->out_len) {
            U.busy = 0;
            c->state = C_SENDING;               /* (nothing is left to: on to the next request) */
            return 1;
        }
        if (G.out == G.in) {
            c->last = now;                      /* it's the cart that is slow */
            if (pw_since(now, U.asked) >= CART_MS) {
                took(PW_SEND_GONE);
                U.busy = 0;
                conn_drop(id);
            }
        }
        return 0;
    case C_ANSWER:
        if (pw_since(now, U.asked) >= CART_MS) {
            give_up(0);
            say(c, 504, "cart");
        }
        return 0;
    case C_DRAIN:
        n = body_read(c, id, buf, sizeof buf);
        if (n < 0 || (n == 0 && pw_since(now, c->last) >= IDLE_MS)) {
            conn_drop(id);
            return 0;
        }
        if (n > 0)
            c->last = now;
        if (!c->body_left) {
            c->state = C_SENDING;
            c->last = now;
        }
        return n > 0;
    case C_SENDING:
        while (c->out_off < c->out_len || c->more_off < c->more_len) {
            int first = c->out_off < c->out_len;
            const char *p = first ? c->out + c->out_off : c->more + c->more_off;
            uint32_t len = first ? (uint32_t)(c->out_len - c->out_off) : c->more_len - c->more_off;
            n = plat_srv_write(id, (const uint8_t *)p, (int)(len > 4096 ? 4096 : len));
            if (n == PLAT_ERR || (n <= 0 && pw_since(now, c->last) >= IDLE_MS)) {
                conn_drop(id);
                return 0;
            }
            if (n <= 0)
                return 0;
            if (first)
                c->out_off = (uint16_t)(c->out_off + n);
            else
                c->more_off += (uint32_t)n;
            c->last = now;
        }
        if (!c->keep) {
            conn_drop(id);                      /* (close sends what's queued first) */
            return 0;
        }
        c->state = C_HEAD;
        c->began = c->last = now;
        c->more = NULL;
        c->more_len = c->out_len = 0;
        return c->in_len > 0;
    default:
        return 0;
    }
}

/* the cart free: the next request that waits, each connection in turn */
static void give_turn(uint32_t now)
{
    for (int k = 1; k <= PLAT_SRV_MAX && !U.busy; k++) {
        int id = (U.turn + k) % PLAT_SRV_MAX;
        conn_t *c = &C[id];
        if (c->state != C_TURN)
            continue;
        uint8_t p[1 + PW_SEND_TEXT_MAX];
        p[0] = c->who;
        if (pw_out_room() < sizeof p)
            return;
        U.turn = (uint8_t)id;
        next_id(id, now);
        c->began = c->last = now;
        if (c->kind != K_PART) {
            uint32_t n = c->length;
            memcpy(p + 1, c->in, n);
            c->in_len = (uint16_t)(c->in_len - n);
            memmove(c->in, c->in + n, c->in_len);
            c->body_left = 0;
            c->state = C_ANSWER;
            pw_send_frame(PW_EV_ASK, U.id, p, (uint16_t)(1 + n));
        } else {
            uint32_t v[3] = { c->offset, c->length, c->crc };
            for (int i = 0; i < 12; i++)
                p[1 + i] = (uint8_t)(v[i / 4] >> (8 * (i % 4)));
            c->state = C_STREAM;
            pw_send_frame(PW_EV_PART, U.id, p, 13);
        }
    }
}

static void take_connections(uint32_t now)
{
    for (int tries = 0; tries < PLAT_SRV_MAX; tries++) {
        int id = plat_srv_accept();
        if (id < 0 || id >= PLAT_SRV_MAX)
            break;
        memset(&C[id], 0, sizeof C[id]);
        C[id].state = C_HEAD;
        C[id].began = C[id].last = now;
    }
    /* all in use: the one that has said nothing the longest makes room */
    int spare = -1, used = 0;
    for (int id = 0; id < PLAT_SRV_MAX; id++) {
        used += C[id].state != C_FREE;
        if (C[id].state == C_HEAD && !C[id].in_len && pw_since(now, C[id].last) >= 1000 &&
            (spare < 0 || pw_since(now, C[id].last) > pw_since(now, C[spare].last)))
            spare = id;
    }
    if (used == PLAT_SRV_MAX && spare >= 0)
        conn_drop(spare);
}

void pw_send_poll(uint32_t now)
{
    if (!U.on)
        return;
    if (pw_since(now, U.heard) >= PW_SEND_SILENT_MS) {
        pw_send_off("the cart went quiet");
        return;
    }
    pw_status_t st;
    pw_status_peek(&st);
    if (st.state == PW_ST_ONLINE && memcmp(st.ip, U.ip, 4)) {
        memcpy(U.ip, st.ip, 4);                 /* the router gave another address */
        plat_web_host(U.ip, U.host, (int)sizeof U.host);
        pw_mdns_start(U.ip, now);
        report();
    }
    pw_mdns_poll(now);
    if (strcmp(U.name_said, pw_mdns_name())) {
        snprintf(U.name_said, sizeof U.name_said, "%s", pw_mdns_name());
        report();
    }
    take_connections(now);
    /* a browser that went away while the cart has its question: the answer
     * is for nobody, but the cart is still at it */
    if (U.busy && U.conn < 0 && pw_since(now, U.asked) >= CART_MS)
        give_up(0);
    if (!U.busy)
        give_turn(now);
    for (int id = 0; id < PLAT_SRV_MAX; id++)
        for (int k = 0; k < 16 && step(id, now); k++)
            ;
    if (!U.busy)
        give_turn(now);
}
