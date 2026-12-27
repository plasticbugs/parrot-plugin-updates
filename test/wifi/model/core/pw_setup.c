/* Setup mode (PROTOCOL.md "Setup"): the adapter's own Wi-Fi network, WPA2
 * with a password made fresh each time, for a phone. A phone that joins it
 * checks for a captive portal, the DNS sends every name here, and the web
 * server answers with a small page: the networks the adapter sees, a
 * password box and Join. The cart's TV follows along through SETUP
 * events. Once online the network stays PW_SETUP_LINGER_MS for the phone
 * to see it worked, then stops.
 *
 * The phone's password goes from the form to the join and nowhere else:
 * not to the cart, not to a log. The request's buffer is wiped after it. */
#include "pw.h"
#include "pw_int.h"
#include "pw_plat.h"
#include <string.h>
#include <stdio.h>

#define REQ_MAX       2048      /* a request: its line, its headers and a form */
#define OUT_MAX       7168      /* an answer */
#define CONN_IDLE_MS  10000u
#define CONN_QUIET_MS 3000u     /* a connection that hasn't said a word (a browser's spare) */
#define PHONES_EVERY  500u

typedef struct {
    uint8_t used;
    uint8_t sending;            /* the answer is made: sending it, then closing */
    uint16_t in_len;
    uint16_t out_len, out_off;
    uint32_t last;
    char in[REQ_MAX + 1];
    char out[OUT_MAX];
} conn_t;

uint64_t pw_web_mem[PW_WEB_MEM / 8];
#define C ((conn_t *)(void *)pw_web_mem)
typedef char setup_fits[sizeof(conn_t) * PLAT_AP_CONNS <= PW_WEB_MEM ? 1 : -1];

static struct {
    uint8_t on;
    uint8_t reason;             /* the last join's, when it failed */
    uint8_t phones;
    uint8_t ssid_len;           /* the network joined or being joined */
    uint8_t ssid[32];
    uint8_t page_seen;
    uint8_t online, failed;
    uint8_t want_scan;
    uint8_t busy_said;          /* the page's last join was refused: busy */
    uint8_t text;               /* the terminal started it: it hears the events */
    char ap_ssid[33];
    char ap_pw[12];
    uint32_t started, online_at, phones_at, page_at;
    /* the last event */
    uint8_t ev_phase, ev_reason, ev_phones, ev_ssid_len;
    uint8_t ev_ssid[32];
    /* the list the page shows (its radio buttons are indexes into it) */
    int nnets;
    pw_net_t nets[PW_SCAN_MAX];
    uint8_t listed;             /* a scan has filled it */
} U;

int pw_setup_on(void)
{
    return U.on;
}

/* ------------------------------------------------------------------ */
/* the network's name and password */

static void make_names(void)
{
    static const char hex[] = "0123456789ABCDEF";
    /* no 0 O 1 l i: it may be typed by hand from the TV */
    static const char abc[] = "abcdefghjkmnpqrstuvwxyz23456789";
    uint8_t id[8];
    plat_board_id(id);
    snprintf(U.ap_ssid, sizeof U.ap_ssid, "ParrotCart-%c%c%c%c", hex[id[6] >> 4], hex[id[6] & 15],
             hex[id[7] >> 4], hex[id[7] & 15]);
    int k = 0;
    while (k < 8) {
        uint8_t r[16];
        plat_random(r, (int)sizeof r);
        for (int i = 0; i < (int)sizeof r && k < 8; i++)
            if (r[i] < 248)                 /* 248 = 8 * 31: each letter as likely */
                U.ap_pw[k++] = abc[r[i] % 31];
    }
    U.ap_pw[8] = 0;
}

/* ------------------------------------------------------------------ */
/* events */

static int phase_now(void)
{
    if (!U.on)
        return PW_PH_OFF;
    if (U.online)
        return PW_PH_ONLINE;
    pw_status_t st;
    pw_status_peek(&st);
    if (st.state == PW_ST_JOINING)
        return PW_PH_JOINING;
    if (U.failed)
        return PW_PH_FAILED;
    if (U.phones || (U.page_seen && pw_since(plat_ms(), U.page_at) < 5000))
        return U.page_seen ? PW_PH_PAGE : PW_PH_PHONE;
    return PW_PH_WAITING;
}

static void report(void)
{
    uint8_t ph = (uint8_t)phase_now();
    uint8_t reason = ph == PW_PH_FAILED ? U.reason : 0;
    uint8_t sl = (ph == PW_PH_JOINING || ph == PW_PH_ONLINE || ph == PW_PH_FAILED) ? U.ssid_len : 0;
    if (ph == U.ev_phase && reason == U.ev_reason && U.phones == U.ev_phones && sl == U.ev_ssid_len &&
        memcmp(U.ssid, U.ev_ssid, sl) == 0)
        return;
    U.ev_phase = ph;
    U.ev_reason = reason;
    U.ev_phones = U.phones;
    U.ev_ssid_len = sl;
    memcpy(U.ev_ssid, U.ssid, sl);
    uint8_t p[4 + 32];
    p[0] = ph;
    p[1] = reason;
    p[2] = U.phones;
    p[3] = sl;
    memcpy(p + 4, U.ssid, sl);
    pw_send_frame(PW_EV_SETUP, 0, p, (uint16_t)(4 + sl));
    static const char *const names[] = { "off", "waiting for a phone", "a phone joined", "the page is open",
                                         "joining", "online", "the join failed" };
    char line[64];
    snprintf(line, sizeof line, "setup: %s, %d phone%s", names[ph], U.phones, U.phones == 1 ? "" : "s");
    plat_log(line);
    if (U.text && pw_text_active())
        pw_text_setup_event(ph, reason, U.phones, U.ssid, sl);
}

/* ------------------------------------------------------------------ */
/* on and off */

static void conn_drop(conn_t *c, int id)
{
    if (c->used)
        plat_srv_close(id);
    memset(c->in, 0, sizeof c->in);     /* a form may have had a password */
    c->used = 0;
    c->sending = 0;
    c->in_len = c->out_len = c->out_off = 0;
}

static void stop_now(void)
{
    if (!U.on)
        return;
    for (int i = 0; i < PLAT_AP_CONNS; i++)
        conn_drop(&C[i], i);
    plat_ap_stop();
    U.on = 0;
    U.phones = 0;
    plat_log("setup: stopped");
}

void pw_setup_reset(void)
{
    stop_now();
    memset(&U, 0, sizeof U);
}

void pw_setup_start(pw_who_t w)
{
    uint8_t result = PW_SU_OK;
    uint32_t now = plat_ms();
    pw_send_off("setup");                   /* (one web server at a time) */
    if (plat_radio_missing()) {
        result = PW_SU_NO_RADIO;
    } else if (U.on) {
        U.started = now;                    /* asked again: its 15 minutes start again */
    } else {
        make_names();
        if (plat_ap_start(U.ap_ssid, U.ap_pw) != 0) {
            plat_log("setup: the network didn't start");
            result = PW_SU_FAILED;
        } else {
            memset(C, 0, sizeof(conn_t) * PLAT_AP_CONNS);
            U.on = 1;
            U.started = now;
            U.phones_at = now;
            U.phones = 0;
            U.page_seen = U.online = U.failed = U.busy_said = 0;
            U.ssid_len = 0;
            U.nnets = 0;
            U.listed = 0;
            U.want_scan = 1;
            U.ev_phase = 0xFF;              /* the first event goes out */
            plat_log("setup: started");
        }
    }
    const char *ssid = result == PW_SU_OK ? U.ap_ssid : "";
    const char *pw = result == PW_SU_OK ? U.ap_pw : "";
    const char *host = result == PW_SU_OK ? plat_ap_host() : "";
    if (w.text) {
        U.text = 1;
        pw_text_setup_started(result, ssid, pw, host);
    } else {
        U.text = 0;
        uint8_t p[1 + 33 + 12 + 64];
        size_t k = 0, n;
        p[k++] = result;
        n = strlen(ssid);
        p[k++] = (uint8_t)n;
        memcpy(p + k, ssid, n);
        k += n;
        n = strlen(pw);
        p[k++] = (uint8_t)n;
        memcpy(p + k, pw, n);
        k += n;
        n = strlen(host);
        if (n > 63)
            n = 63;
        p[k++] = (uint8_t)n;
        memcpy(p + k, host, n);
        k += n;
        pw_send_frame(PW_R_SETUP, w.tag, p, (uint16_t)k);
    }
    report();
}

void pw_setup_stop(pw_who_t w)
{
    stop_now();
    if (w.text) {
        pw_text_setup_event(PW_PH_OFF, 0, 0, NULL, 0);
    } else {
        uint8_t r = 0;
        pw_send_frame(PW_R_SETUP_STOP, w.tag, &r, 1);
    }
    report();
}

void pw_setup_host_gone(void)
{
    if (U.on)
        plat_log("setup: the host went away");
    stop_now();
    U.ev_phase = PW_PH_OFF;                 /* nobody to tell */
}

/* ------------------------------------------------------------------ */
/* what the engine tells it */

void pw_setup_scan_done(const pw_net_t *nets, int n)
{
    if (!U.on)
        return;
    U.nnets = n;
    memcpy(U.nets, nets, sizeof nets[0] * (size_t)n);
    U.listed = 1;
}

void pw_setup_busy(void)
{
    U.busy_said = 1;
}

void pw_setup_join_end(int reason, const uint8_t *ssid, int len)
{
    if (!U.on)
        return;
    if (len > 32)
        len = 32;
    U.ssid_len = (uint8_t)len;
    memcpy(U.ssid, ssid, (size_t)len);
    if (reason == PW_RS_OK) {
        U.online = 1;
        U.failed = 0;
        U.online_at = plat_ms();
    } else {
        U.failed = 1;
        U.reason = (uint8_t)reason;
    }
}

/* ------------------------------------------------------------------ */
/* the page */

static void put(conn_t *c, const char *s)
{
    size_t n = strlen(s);
    if (c->out_len + n > OUT_MAX)
        n = OUT_MAX - c->out_len;
    memcpy(c->out + c->out_len, s, n);
    c->out_len = (uint16_t)(c->out_len + n);
}

/* bytes (an SSID), HTML-escaped; control bytes as '?' */
static void put_html(conn_t *c, const uint8_t *s, int n)
{
    for (int i = 0; i < n; i++) {
        char one[2] = { (char)s[i], 0 };
        switch (s[i]) {
        case '&': put(c, "&amp;"); break;
        case '<': put(c, "&lt;"); break;
        case '>': put(c, "&gt;"); break;
        case '"': put(c, "&quot;"); break;
        case '\'': put(c, "&#39;"); break;
        default:
            if (s[i] < 0x20 || s[i] == 0x7F)
                one[0] = '?';
            put(c, one);
        }
    }
}

static const char *reason_words(int r)
{
    switch (r) {
    case PW_RS_NOT_FOUND: return "That network isn't in range.";
    case PW_RS_PASSWORD: return "The password is wrong.";
    case PW_RS_NO_ADDRESS: return "The network gave no address.";
    case PW_RS_TIMEOUT: return "Joining took too long.";
    case PW_RS_LOST: return "The connection dropped.";
    case PW_RS_CHIP: return "The adapter's Wi-Fi failed.";
    case PW_RS_BAD_REQUEST: return "That name or password is too long.";
    default: return "It didn't work.";
    }
}

static void page_top(conn_t *c, int refresh)
{
    put(c, "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
           "<title>Parrot Cart Wi-Fi</title>");
    if (refresh)
        put(c, "<meta http-equiv=\"refresh\" content=\"2\">");
    put(c, "<style>body{font-family:-apple-system,sans-serif;margin:1em;max-width:32em;font-size:1.1em}"
           "label{display:block;padding:.45em 0}input[type=text],input[type=password]"
           "{display:block;width:100%;box-sizing:border-box;font-size:1.1em;padding:.4em;margin-top:.2em}"
           "button{font-size:1.1em;padding:.5em 1.5em;margin:.8em 0}.e{color:#b00}.d{color:#666}</style>"
           "</head><body><h1>Parrot Cart Wi-Fi</h1>");
}

static void page_form(conn_t *c, const char *note, int error)
{
    if (note) {
        put(c, error ? "<p class=\"e\">" : "<p>");
        put(c, note);
        put(c, "</p>");
    }
    if (!U.listed) {
        put(c, "<p>Looking for networks...</p>");
        return;
    }
    put(c, "<form method=\"post\" action=\"/join\"><p>Pick your Wi-Fi network.</p>");
    if (!U.nnets)
        put(c, "<p class=\"d\">No networks found.</p>");
    for (int i = 0; i < U.nnets && c->out_len + 1600 < OUT_MAX; i++) {
        char b[64];
        snprintf(b, sizeof b, "<label><input type=\"radio\" name=\"n\" value=\"%d\"%s> ", i,
                 i == 0 ? " checked" : "");
        put(c, b);
        put_html(c, U.nets[i].ssid, U.nets[i].ssid_len);
        if (!U.nets[i].secure)
            put(c, " <span class=\"d\">(open)</span>");
        put(c, "</label>");
    }
    put(c, "<label>Or type its name<input type=\"text\" name=\"name\" maxlength=\"32\" "
           "autocapitalize=\"off\" autocorrect=\"off\" spellcheck=\"false\"></label>"
           "<label>Password<input type=\"password\" name=\"pw\" id=\"p\" maxlength=\"63\" "
           "autocapitalize=\"off\" autocorrect=\"off\" spellcheck=\"false\"></label>"
           "<label class=\"d\"><input type=\"checkbox\" onclick=\"document.getElementById('p').type="
           "this.checked?'text':'password'\"> Show the password</label>"
           "<button type=\"submit\">Join</button></form>"
           "<p><a href=\"/scan\">Look for networks again</a></p>");
}

static void answer_page(conn_t *c, const char *note, int error, int refresh)
{
    U.page_seen = 1;
    U.page_at = plat_ms();
    page_top(c, refresh || !U.listed);
    page_form(c, note, error);
    put(c, "</body></html>");
}

static void answer_status(conn_t *c)
{
    int ph = phase_now();
    if (U.busy_said) {
        U.busy_said = 0;
        answer_page(c, "The adapter is busy. Try again in a moment.", 1, 0);
        return;
    }
    if (ph == PW_PH_JOINING || ph == PW_PH_ONLINE) {
        U.page_seen = 1;
        U.page_at = plat_ms();
        page_top(c, ph == PW_PH_JOINING);
        put(c, ph == PW_PH_JOINING ? "<p>Joining " : "<p>Done. Parrot Cart is online through ");
        put_html(c, U.ssid, U.ssid_len);
        put(c, ph == PW_PH_JOINING ? "...</p><p class=\"d\">Your phone may leave this network while "
                                     "the adapter joins yours. The TV shows how it went.</p>"
                                   : ". You can close this page.</p>");
        put(c, "</body></html>");
        return;
    }
    if (ph == PW_PH_FAILED) {
        char b[96];
        snprintf(b, sizeof b, "That didn't work. %s", reason_words(U.reason));
        answer_page(c, b, 1, 0);
        return;
    }
    answer_page(c, NULL, 0, 0);
}

/* the head in front of the body made in c->out */
static void finish(conn_t *c, const char *status, const char *location)
{
    char h[256];
    int n;
    if (location)
        n = snprintf(h, sizeof h, "HTTP/1.1 %s\r\nLocation: http://%s%s\r\nContent-Length: 0\r\n"
                     "Cache-Control: no-store\r\nConnection: close\r\n\r\n", status, plat_ap_host(), location);
    else
        n = snprintf(h, sizeof h, "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\n"
                     "Content-Length: %u\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                     status, (unsigned)c->out_len);
    if (n < 0 || n >= (int)sizeof h)
        n = 0;
    if (location)
        c->out_len = 0;
    if (c->out_len + (size_t)n > OUT_MAX)
        c->out_len = (uint16_t)(OUT_MAX - (size_t)n);
    memmove(c->out + n, c->out, c->out_len);
    memcpy(c->out, h, (size_t)n);
    c->out_len = (uint16_t)(c->out_len + n);
    c->out_off = 0;
    c->sending = 1;
}

/* ------------------------------------------------------------------ */
/* requests */

static int lower(int ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch;
}

/* a header's value (ASCII, case kept), "" if it isn't there */
static void header(const char *head, const char *name, char *out, size_t max)
{
    size_t nl = strlen(name);
    out[0] = 0;
    for (const char *s = strstr(head, "\r\n"); s; s = strstr(s + 2, "\r\n")) {
        const char *h = s + 2;
        size_t i = 0;
        while (i < nl && h[i] && lower(h[i]) == name[i])
            i++;
        if (i < nl || h[i] != ':')
            continue;
        h += nl + 1;
        while (*h == ' ' || *h == '\t')
            h++;
        size_t k = 0;
        while (h[k] && h[k] != '\r' && k + 1 < max) {
            out[k] = h[k];
            k++;
        }
        while (k && (out[k - 1] == ' ' || out[k - 1] == '\t'))
            k--;
        out[k] = 0;
        return;
    }
}

static int hexval(int ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    ch = lower(ch);
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

/* a form field, decoded: its length, -1 if it isn't there, -2 if over max */
static int field(const char *body, size_t len, const char *key, uint8_t *out, int max)
{
    size_t kl = strlen(key);
    size_t i = 0;
    while (i < len) {
        size_t end = i;
        while (end < len && body[end] != '&')
            end++;
        if (end - i > kl && body[i + kl] == '=' && memcmp(body + i, key, kl) == 0) {
            int n = 0;
            for (size_t k = i + kl + 1; k < end; k++) {
                int ch = (unsigned char)body[k];
                if (ch == '+') {
                    ch = ' ';
                } else if (ch == '%' && k + 2 < end && hexval(body[k + 1]) >= 0 && hexval(body[k + 2]) >= 0) {
                    ch = hexval(body[k + 1]) * 16 + hexval(body[k + 2]);
                    k += 2;
                }
                if (n >= max)
                    return -2;
                out[n++] = (uint8_t)ch;
            }
            return n;
        }
        if (end - i == kl && memcmp(body + i, key, kl) == 0)
            return 0;
        i = end + 1;
    }
    return -1;
}

static void join_form(conn_t *c, const char *body, size_t len)
{
    uint8_t name[33], pw[64], num[8];
    int nl = field(body, len, "name", name, 32);
    int pl = field(body, len, "pw", pw, 63);
    int il = field(body, len, "n", num, 7);
    const uint8_t *ssid = NULL;
    int sl = 0, secure = 1;
    if (nl == -2 || pl == -2) {
        answer_page(c, "That name or password is too long.", 1, 0);
    } else if (nl > 0) {
        ssid = name;
        sl = nl;
    } else if (il > 0) {
        int k = 0;
        for (int i = 0; i < il; i++)
            k = (num[i] >= '0' && num[i] <= '9' && k < 1000) ? k * 10 + (num[i] - '0') : 1000;
        if (k < U.nnets) {
            ssid = U.nets[k].ssid;
            sl = U.nets[k].ssid_len;
            secure = U.nets[k].secure;
        }
    }
    if (pl < 0)
        pl = 0;
    if (!c->out_len) {
        if (!ssid) {
            answer_page(c, "Pick your network first.", 1, 0);
        } else if (secure && pl == 0 && nl <= 0) {
            answer_page(c, "Type the password.", 1, 0);
        } else {
            pw_who_t w = { 0, 0, 1 };
            uint8_t copy[32];
            memcpy(copy, ssid, (size_t)sl);         /* (the list can change under it) */
            U.busy_said = 0;
            U.ssid_len = (uint8_t)sl;
            memcpy(U.ssid, copy, (size_t)sl);
            U.failed = 0;
            pw_req_join(w, copy, sl, pw, secure ? pl : 0, 1);
            finish(c, "303 See Other", "/status");
        }
    }
    memset(pw, 0, sizeof pw);
}

/* the Host header names this server: its address, ":80" or not */
static int our_host(const char *host)
{
    const char *me = plat_ap_host();
    size_t n = strlen(me);
    for (size_t i = 0; i < n; i++)
        if (lower(host[i]) != lower(me[i]))
            return 0;
    return !host[n] || !strcmp(host + n, ":80");
}

/* A phone's own check for a captive portal, not a person at the page:
 * iOS's and macOS's (CaptiveNetworkSupport, which follows the redirect to
 * the page) and Windows' (Microsoft NCSI). Android's never follows it. */
static int is_check(const char *ua)
{
    return strstr(ua, "CaptiveNetworkSupport") != NULL || strstr(ua, "Microsoft NCSI") != NULL;
}

static void handle(conn_t *c)
{
    char *head_end = strstr(c->in, "\r\n\r\n");
    *head_end = 0;
    char method[8] = "", path[128] = "", host[80];
    {
        const char *s = c->in;
        int k = 0;
        while (*s && *s != ' ' && k < 7)
            method[k++] = *s++;
        method[k] = 0;
        while (*s == ' ')
            s++;
        k = 0;
        while (*s && *s != ' ' && *s != '?' && k < 127)
            path[k++] = *s++;
        path[k] = 0;
    }
    header(c->in, "host", host, sizeof host);
    char ua[64];
    header(c->in, "user-agent", ua, sizeof ua);
    const char *body = head_end + 4;
    size_t blen = c->in_len - (size_t)(body - c->in);
    uint8_t seen = U.page_seen;
    uint32_t seen_at = U.page_at;

    c->out_len = 0;
    if (host[0] && !our_host(host)) {
        /* Any other site, and every phone's captive-portal check: here
         * instead, at once. A redirect is what each of them takes as a
         * captive portal: iOS and macOS (captive.apple.com and their other
         * hosts, /hotspot-detect.html), Android and Samsung (/generate_204
         * on connectivitycheck.gstatic.com, clients3.google.com,
         * connectivitycheck.samsung.com...), Windows (www.msftconnecttest.com
         * /connecttest.txt, www.msftncsi.com/ncsi.txt), Firefox, Linux. */
        finish(c, "302 Found", "/");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/join")) {
        join_form(c, body, blen);
        if (!c->sending)
            finish(c, "200 OK", NULL);
    } else if (!strcmp(method, "GET") && !strcmp(path, "/scan")) {
        U.want_scan = 1;
        U.listed = 0;
        finish(c, "303 See Other", "/");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/status")) {
        answer_status(c);
        finish(c, "200 OK", NULL);
    } else if (!strcmp(method, "GET") && (!strcmp(path, "/") || !strcmp(path, "/index.html"))) {
        int ph = phase_now();
        if (ph == PW_PH_JOINING || ph == PW_PH_ONLINE || ph == PW_PH_FAILED)
            answer_status(c);
        else
            answer_page(c, NULL, 0, 0);
        finish(c, "200 OK", NULL);
    } else if (!strcmp(path, "/favicon.ico")) {
        finish(c, "404 Not Found", NULL);
    } else {
        finish(c, "302 Found", "/");
    }
    if (is_check(ua)) {
        /* the phone looked by itself: the page isn't open on it yet */
        U.page_seen = seen;
        U.page_at = seen_at;
    }
    memset(c->in, 0, sizeof c->in);
    c->in_len = 0;
}

/* a whole request yet? (its head, and the body its Content-Length says) */
static int request_in(conn_t *c)
{
    char *e = strstr(c->in, "\r\n\r\n");
    if (!e)
        return 0;
    char cl[16];
    char save = e[2];
    e[2] = 0;                                   /* the head only */
    header(c->in, "content-length", cl, sizeof cl);
    e[2] = save;
    unsigned long want = 0;
    for (const char *s = cl; *s >= '0' && *s <= '9'; s++)
        want = want * 10 + (unsigned long)(*s - '0');
    return (size_t)(e + 4 - c->in) + want <= c->in_len;
}

static void serve(uint32_t now)
{
    for (int tries = 0; tries < PLAT_AP_CONNS; tries++) {
        int id = plat_srv_accept();
        if (id < 0 || id >= PLAT_AP_CONNS)
            break;
        conn_t *c = &C[id];
        memset(c->in, 0, sizeof c->in);
        c->used = 1;
        c->sending = 0;
        c->in_len = c->out_len = c->out_off = 0;
        c->last = now;
    }
    for (int id = 0; id < PLAT_AP_CONNS; id++) {
        conn_t *c = &C[id];
        if (!c->used)
            continue;
        if (!c->sending) {
            int n = plat_srv_read(id, (uint8_t *)c->in + c->in_len, REQ_MAX - c->in_len);
            if (n == PLAT_EOF || n == PLAT_ERR) {
                conn_drop(c, id);
                continue;
            }
            if (n > 0) {
                c->in_len = (uint16_t)(c->in_len + n);
                c->in[c->in_len] = 0;
                c->last = now;
                if (memchr(c->in, 0, c->in_len)) {      /* not text: not a browser */
                    conn_drop(c, id);
                    continue;
                }
                if (request_in(c)) {
                    handle(c);
                } else if (c->in_len >= REQ_MAX) {
                    memset(c->in, 0, sizeof c->in);
                    c->out_len = 0;
                    finish(c, "413 Too Large", NULL);
                }
            }
        }
        if (c->sending) {
            while (c->out_off < c->out_len) {
                int w = plat_srv_write(id, (const uint8_t *)c->out + c->out_off, c->out_len - c->out_off);
                if (w == PLAT_ERR) {
                    conn_drop(c, id);
                    break;
                }
                if (w <= 0)
                    break;
                c->out_off = (uint16_t)(c->out_off + w);
                c->last = now;
            }
            if (c->used && c->out_off >= c->out_len) {
                conn_drop(c, id);           /* close sends what's queued first */
                continue;
            }
        }
        if (c->used && pw_since(now, c->last) >= (c->in_len || c->sending ? CONN_IDLE_MS : CONN_QUIET_MS))
            conn_drop(c, id);
    }
}

void pw_setup_poll(uint32_t now)
{
    if (U.on) {
        pw_status_t st;
        pw_status_peek(&st);
        if (st.state == PW_ST_JOINING) {
            U.ssid_len = st.ssid_len;
            memcpy(U.ssid, st.ssid, st.ssid_len);
            U.failed = 0;
        }
        if (U.online && pw_since(now, U.online_at) >= PW_SETUP_LINGER_MS) {
            plat_log("setup: online, so the setup network stops");
            stop_now();
        } else if (!U.online && st.state != PW_ST_JOINING && pw_since(now, U.started) >= PW_SETUP_MAX_MS) {
            plat_log("setup: 15 minutes, so it stops");
            stop_now();
        }
    }
    if (U.on) {
        if (pw_since(now, U.phones_at) >= PHONES_EVERY) {
            U.phones_at = now;
            int k = plat_ap_clients();
            U.phones = (uint8_t)(k < 0 ? 0 : k > 255 ? 255 : k);
        }
        if (U.want_scan && pw_scan_for_setup())
            U.want_scan = 0;
        serve(now);
    }
    report();
}
