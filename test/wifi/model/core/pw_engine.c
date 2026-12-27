/* The protocol engine: frames in and out, requests, Wi-Fi state, the GET
 * with its credit window, and the LED. See PROTOCOL.md. */
#include "pw.h"
#include "pw_int.h"
#include "pw_plat.h"
#include "pw_frame.h"
#include "pw_fetch.h"
#include "pw_creds.h"
#include "pw_sha256.h"
#include "pw_tls.h"
#include "pw_fuji.h"
#include "pw_tnfs.h"
#include <string.h>
#include <stdio.h>

/* ------------------------------------------------------------------ */
/* output queue: whole frames and text, drained to USB as there's room */

#define OUTQ_SIZE    8192
#define OUT_RESERVE  512    /* kept free of DATA for replies, END and events */

static uint8_t s_outq[OUTQ_SIZE];
static size_t s_oq_head, s_oq_len;
static uint32_t s_oq_drained;       /* bytes written to USB so far */
static uint64_t s_data_total;       /* DATA body bytes, never reset */

static size_t oq_room(void)
{
    return OUTQ_SIZE - s_oq_len;
}

static void oq_put(const uint8_t *p, size_t n)
{
    size_t tail = (s_oq_head + s_oq_len) % OUTQ_SIZE;
    size_t first = OUTQ_SIZE - tail;
    if (first > n)
        first = n;
    memcpy(s_outq + tail, p, first);
    memcpy(s_outq, p + first, n - first);
    s_oq_len += n;
}

static void oq_drain(void)
{
    while (s_oq_len) {
        int room = plat_usb_room();
        if (room <= 0)
            return;
        size_t chunk = OUTQ_SIZE - s_oq_head;
        if (chunk > s_oq_len)
            chunk = s_oq_len;
        if (chunk > (size_t)room)
            chunk = (size_t)room;
        int w = plat_usb_write(s_outq + s_oq_head, (int)chunk);
        if (w <= 0)
            return;
        s_oq_head = (s_oq_head + (size_t)w) % OUTQ_SIZE;
        s_oq_len -= (size_t)w;
        s_oq_drained += (uint32_t)w;
    }
}

const char *pw_opt_version;
int pw_opt_protocol1;
uint16_t pw_opt_features = 0xFFFF;

static int send_frame(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    static uint8_t fr[PW_FRAME_MAX];
    if (oq_room() < (size_t)n + 7) {
        plat_log("usb: no room, a frame was dropped");
        return -1;
    }
    size_t k = pw_frame_encode(fr, type, tag, p, n);
    oq_put(fr, k);
    plat_log_frame(1, type, tag, n);
    return 0;
}

size_t pw_out_room(void)
{
    size_t r = oq_room();
    return r > 7 + OUT_RESERVE ? r - 7 - OUT_RESERVE : 0;
}

int pw_send_frame(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    return send_frame(type, tag, p, n);
}

void pw_out_textn(const char *s, size_t n)
{
    if (oq_room() < n + OUT_RESERVE)
        return;                     /* nobody is reading: drop text */
    oq_put((const uint8_t *)s, n);
}

void pw_out_text(const char *s)
{
    pw_out_textn(s, strlen(s));
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void send_error(uint8_t tag, uint8_t code, uint8_t type)
{
    uint8_t p[2] = { code, type };
    send_frame(PW_R_ERROR, tag, p, 2);
}

int pw_send(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    return send_frame(type, tag, p, n);
}

void pw_send_error(uint8_t tag, uint8_t code, uint8_t type)
{
    send_error(tag, code, type);
}

static void busy(pw_who_t w, uint8_t type)
{
    if (w.setup)
        pw_setup_busy();
    else if (w.text)
        pw_text_busy();
    else
        send_error(w.tag, PW_ERR_BUSY, type);
}

/* ------------------------------------------------------------------ */
/* Wi-Fi */

static struct {
    uint8_t state, reason;
    uint8_t ip[4];
    pw_creds_t saved;
    uint8_t has_saved;
    pw_creds_t cur;             /* the network joined or being joined */
    uint8_t join_active;        /* a join attempt is running */
    uint8_t req;                /* a JOIN request is running */
    pw_who_t req_who;
    uint8_t req_save;
    uint8_t pending;            /* the requested join waits for a scan to end */
    uint32_t attempt_start, last_attempt;
    uint32_t last_check;
    pw_status_t last_ev;        /* the last state reported */
} W;

static struct {
    uint8_t running;
    uint8_t has_owner;          /* a request (who) waits for it */
    uint8_t for_setup;          /* setup's page wants the list too */
    pw_who_t who;
    uint32_t start;
    int count;
    pw_net_t nets[PW_SCAN_MAX];
} S;

/* with_rssi: ask the chip for the signal (an ioctl on the Pico: not
 * on every loop) */
static void status_fill(pw_status_t *s, int with_rssi)
{
    memset(s, 0, sizeof *s);
    s->state = W.state;
    s->reason = W.reason;
    s->saved = W.has_saved;
    if (W.state == PW_ST_ONLINE) {
        if (with_rssi) {
            int r = plat_wifi_rssi();
            s->rssi = (int8_t)(r < -128 ? -128 : r > 0 ? 0 : r);
        }
        memcpy(s->ip, W.ip, 4);
    }
    const pw_creds_t *c = NULL;
    if (W.state == PW_ST_JOINING || W.state == PW_ST_ONLINE)
        c = &W.cur;
    else if (W.has_saved)
        c = &W.saved;
    if (c) {
        s->ssid_len = c->ssid_len;
        memcpy(s->ssid, c->ssid, c->ssid_len);
    }
}

void pw_status_get(pw_status_t *s)
{
    status_fill(s, 1);
}

void pw_status_peek(pw_status_t *s)
{
    status_fill(s, 0);
}

size_t pw_status_block(uint8_t *p, const pw_status_t *s);

int pw_online(void)
{
    return W.state == PW_ST_ONLINE;
}

static size_t status_block(uint8_t *p, const pw_status_t *s)
{
    return pw_status_block(p, s);
}

/* the radio's power save: on (the chip's default) unless the host turned
 * it off; back on when the host goes away */
static uint8_t s_power_save = 1;

int pw_power_save_on(void)
{
    return s_power_save;
}

int pw_power_save(int on)
{
    if (plat_radio_missing())
        return 1;
    if (plat_wifi_power_save(on != 0))
        return 2;
    s_power_save = (uint8_t)(on != 0);
    plat_log(on ? "wifi: power save on" : "wifi: power save off");
    return 0;
}

/* WIFI_INFO's reply: state, known, MAC, IP, netmask, gateway, DNS, DNS 2,
 * BSSID, power save */
void pw_wifi_info(uint8_t *r)
{
    plat_wifi_info_t i;
    int online = W.state == PW_ST_ONLINE;
    plat_wifi_info(&i, online);
    memset(r, 0, PW_WIFI_INFO_LEN);
    r[0] = W.state;
    r[1] = (uint8_t)online;
    memcpy(r + 2, i.mac, 6);
    if (online) {
        memcpy(r + 8, W.ip, 4);
        memcpy(r + 12, i.netmask, 4);
        memcpy(r + 16, i.gateway, 4);
        memcpy(r + 20, i.dns, 4);
        memcpy(r + 24, i.dns2, 4);
        memcpy(r + 28, i.bssid, 6);
    }
    r[34] = s_power_save;
}

size_t pw_status_block(uint8_t *p, const pw_status_t *s)
{
    p[0] = s->state;
    p[1] = s->reason;
    p[2] = (uint8_t)s->rssi;
    p[3] = s->saved;
    memcpy(p + 4, s->ip, 4);
    p[8] = s->ssid_len;
    memcpy(p + 9, s->ssid, s->ssid_len);
    return 9u + s->ssid_len;
}

/* Sends a STATUS event when the state, reason, saved flag, address or
 * network changed (not for RSSI). */
static void report_changes(void)
{
    pw_status_t s;
    status_fill(&s, 0);
    if (memcmp(&s, &W.last_ev, sizeof s) == 0)
        return;
    W.last_ev = s;
    status_fill(&s, 1);
    uint8_t p[48];
    send_frame(PW_EV_STATUS, 0, p, (uint16_t)status_block(p, &s));
    char line[96];
    snprintf(line, sizeof line, "wifi: %s (%s)", pw_state_name(s.state), pw_reason_name(s.reason));
    plat_log(line);
    if (pw_text_active())
        pw_text_wifi_event(&s);
}

static void join_reply(int reason)
{
    pw_status_t s;
    pw_status_get(&s);
    if (W.req_who.setup) {
        /* the page reads the state (setup.c) */
    } else if (W.req_who.text) {
        pw_text_join_done(reason, &s);
    } else {
        uint8_t p[48];
        p[0] = (uint8_t)reason;
        size_t n = 1 + status_block(p + 1, &s);
        send_frame(PW_R_JOIN, W.req_who.tag, p, (uint16_t)n);
    }
    W.req = 0;
}

static void join_end(int reason)
{
    W.join_active = 0;
    if (reason == PW_RS_OK) {
        W.state = PW_ST_ONLINE;
        W.reason = PW_RS_OK;
        if (!s_power_save && plat_wifi_power_save(0))   /* kept off across joins */
            plat_log("wifi: couldn't keep power save off");
        if (W.req && W.req_save) {
            uint8_t rec[PW_CREDS_REC];
            pw_creds_pack(&W.cur, rec);
            if (plat_creds_save(rec, PW_CREDS_REC) == 0) {
                W.saved = W.cur;
                W.has_saved = 1;
            } else {
                plat_log("wifi: couldn't save the network");
            }
        }
    } else {
        plat_wifi_leave();
        memset(W.ip, 0, 4);
        W.state = W.has_saved ? PW_ST_OFFLINE : PW_ST_NONE;
        W.reason = (uint8_t)reason;
    }
    if (W.req)
        join_reply(reason);
    pw_setup_join_end(reason, W.cur.ssid, W.cur.ssid_len);
}

static void join_begin(const pw_creds_t *c, uint32_t now)
{
    if (W.join_active || W.state == PW_ST_ONLINE)
        plat_wifi_leave();
    W.cur = *c;
    memset(W.ip, 0, 4);
    W.attempt_start = now;
    W.last_attempt = now;
    W.state = PW_ST_JOINING;
    W.reason = PW_RS_OK;
    if (plat_wifi_join(c->ssid, c->ssid_len, c->pw, c->pw_len)) {
        plat_log("wifi: the chip didn't start the join");
        join_end(PW_RS_CHIP);
        return;
    }
    W.join_active = 1;
}

static void wifi_poll(uint32_t now)
{
    uint8_t ip[4] = { 0, 0, 0, 0 };
    if (W.pending && !S.running) {
        W.pending = 0;
        join_begin(&W.cur, now);
    }
    if (W.join_active) {
        int s = plat_wifi_status(ip);
        if (s == PLAT_WIFI_UP) {
            memcpy(W.ip, ip, 4);
            join_end(PW_RS_OK);
        } else if (s == PLAT_WIFI_NONET) {
            join_end(PW_RS_NOT_FOUND);
        } else if (s == PLAT_WIFI_BADAUTH) {
            join_end(PW_RS_PASSWORD);
        } else if (s == PLAT_WIFI_FAIL) {
            /* the chip doesn't say why; with a password, it's most likely that */
            join_end(W.cur.pw_len ? PW_RS_PASSWORD : PW_RS_NOT_FOUND);
        } else if (pw_since(now, W.attempt_start) >= PW_JOIN_TIMEOUT_MS) {
            join_end(s == PLAT_WIFI_NOIP ? PW_RS_NO_ADDRESS : PW_RS_TIMEOUT);
        }
    } else if (W.state == PW_ST_ONLINE) {
        if (pw_since(now, W.last_check) >= 100) {
            W.last_check = now;
            int s = plat_wifi_status(ip);
            if (s != PLAT_WIFI_UP) {
                plat_wifi_leave();
                memset(W.ip, 0, 4);
                W.state = W.has_saved ? PW_ST_OFFLINE : PW_ST_NONE;
                W.reason = PW_RS_LOST;
            } else if (memcmp(ip, W.ip, 4) != 0) {
                memcpy(W.ip, ip, 4);
            }
        }
    } else if (W.state == PW_ST_OFFLINE && W.has_saved && !S.running && !W.req && !pw_setup_on()) {
        if (pw_since(now, W.last_attempt) >= PW_RETRY_MS)
            join_begin(&W.saved, now);
    }
}

/* scan results: each name once, the strongest; no hidden ones; up to 24 */
void pw_scan_result(const uint8_t *ssid, int len, int rssi, int channel, int secure)
{
    if (!S.running || len <= 0 || len > 32)
        return;
    int named = 0;
    for (int i = 0; i < len; i++)
        if (ssid[i])
            named = 1;
    if (!named)
        return;
    if (rssi < -128)
        rssi = -128;
    if (rssi > 0)
        rssi = 0;
    for (int i = 0; i < S.count; i++) {
        pw_net_t *n = &S.nets[i];
        if (n->ssid_len == len && memcmp(n->ssid, ssid, (size_t)len) == 0) {
            if (rssi > n->rssi) {
                n->rssi = (int8_t)rssi;
                n->channel = (uint8_t)channel;
                n->secure = (uint8_t)(secure != 0);
            }
            return;
        }
    }
    pw_net_t *slot = NULL;
    if (S.count < PW_SCAN_MAX) {
        slot = &S.nets[S.count++];
    } else {
        int weak = 0;
        for (int i = 1; i < S.count; i++)
            if (S.nets[i].rssi < S.nets[weak].rssi)
                weak = i;
        if (rssi <= S.nets[weak].rssi)
            return;
        slot = &S.nets[weak];
    }
    slot->rssi = (int8_t)rssi;
    slot->channel = (uint8_t)channel;
    slot->secure = (uint8_t)(secure != 0);
    slot->ssid_len = (uint8_t)len;
    memcpy(slot->ssid, ssid, (size_t)len);
}

static void scan_finish(void)
{
    S.running = 0;
    int owned = S.has_owner;
    S.has_owner = 0;
    /* strongest first (insertion sort keeps equal ones in order) */
    for (int i = 1; i < S.count; i++) {
        pw_net_t t = S.nets[i];
        int j = i - 1;
        while (j >= 0 && S.nets[j].rssi < t.rssi) {
            S.nets[j + 1] = S.nets[j];
            j--;
        }
        S.nets[j + 1] = t;
    }
    char line[48];
    snprintf(line, sizeof line, "scan: %d networks", S.count);
    plat_log(line);
    if (S.for_setup) {
        S.for_setup = 0;
        pw_setup_scan_done(S.nets, S.count);
    }
    if (!owned)
        return;
    if (S.who.text) {
        pw_text_scan_done(S.nets, S.count);
        return;
    }
    static uint8_t p[1 + PW_SCAN_MAX * 36];
    size_t k = 0;
    p[k++] = (uint8_t)S.count;
    for (int i = 0; i < S.count; i++) {
        p[k++] = (uint8_t)S.nets[i].rssi;
        p[k++] = S.nets[i].secure;
        p[k++] = S.nets[i].channel;
        p[k++] = S.nets[i].ssid_len;
        memcpy(p + k, S.nets[i].ssid, S.nets[i].ssid_len);
        k += S.nets[i].ssid_len;
    }
    send_frame(PW_R_SCAN, S.who.tag, p, (uint16_t)k);
}

static void scan_poll(uint32_t now)
{
    if (S.running && (!plat_wifi_scan_busy() || pw_since(now, S.start) >= PW_SCAN_TIMEOUT_MS))
        scan_finish();
}

/* ------------------------------------------------------------------ */
/* GET */

static pw_fetch_t F;
static pw_tnfs_t T;             /* a TNFS GET (protocol 2) */
static struct {
    uint8_t active;             /* 0 none, 1 binary, 2 terminal */
    uint8_t tnfs;               /* from TNFS (T), not HTTP (F) */
    uint8_t tag;
    uint8_t head_sent;
    uint8_t blocked;
    uint8_t shown_redirects;
    uint32_t window, unacked;
    uint64_t sent;
    uint32_t t_start, t_head, last_data, blocked_since;
    uint32_t drained_seen;
    pw_sha256_t sha;
} G;

int pw_get_running(void)
{
    return G.active;
}

/* the GET's source: F for http(s), T for tnfs */
#define SRC(field) (G.tnfs ? T.field : F.field)

static int src_poll(uint32_t now)
{
    return G.tnfs ? pw_tnfs_poll(&T, now) : pw_fetch_poll(&F, now);
}

static int src_read(uint8_t *buf, size_t n, uint32_t now)
{
    return G.tnfs ? pw_tnfs_read(&T, buf, n, now) : pw_fetch_read(&F, buf, n, now);
}

static void src_stop(void)
{
    if (G.tnfs)
        pw_tnfs_stop(&T);
    else
        pw_fetch_stop(&F);
}

static void get_end(int result, int status, int32_t detail)
{
    uint32_t now = plat_ms();
    char line[96];
    snprintf(line, sizeof line, "get: %s, status %d, %lu bytes, detail %ld", pw_result_name(result),
             status, (unsigned long)G.sent, (long)detail);
    plat_log(line);
    if (G.active == 2) {
        uint8_t sum[32];
        pw_sha256_final(&G.sha, sum);
        uint32_t body_ms = G.head_sent ? pw_since(now, G.t_head) : 0;
        uint32_t conn_ms = pw_since(G.head_sent ? G.t_head : now, G.t_start);
        pw_text_get_end(result, status, detail, G.sent, conn_ms, body_ms, sum);
    } else {
        uint8_t p[11];
        p[0] = (uint8_t)result;
        put16(p + 1, (uint16_t)status);
        put32(p + 3, (uint32_t)G.sent);
        put32(p + 7, (uint32_t)detail);
        send_frame(PW_R_END, G.tag, p, 11);
    }
    src_stop();
    G.active = 0;
}

void pw_req_get(pw_who_t w, uint32_t window, const char *url, size_t n)
{
    /* the terminal's get takes tnfs:// too */
    pw_req_get_src(w, window, url, n, w.text && n >= 7 && !strncmp(url, "tnfs://", 7));
}

void pw_req_get_src(pw_who_t w, uint32_t window, const char *url, size_t n, int tnfs)
{
    if (G.active || pw_send_on()) {
        busy(w, PW_T_GET);
        return;
    }
    uint32_t now = plat_ms();
    memset(&G, 0, sizeof G);
    G.active = w.text ? 2 : 1;
    G.tag = w.tag;
    G.window = window;
    G.t_start = now;
    G.drained_seen = s_oq_drained;
    G.tnfs = (uint8_t)(tnfs != 0);
    pw_sha256_init(&G.sha);
    if (W.state != PW_ST_ONLINE) {
        get_end(PW_NO_WIFI, 0, 0);
        return;
    }
    if (G.tnfs)
        pw_tnfs_start(&T, url, n, 1, now);
    else
        pw_fetch_start(&F, url, n, now);
    if (SRC(state) == PW_F_DONE)
        get_end(SRC(result), SRC(status), SRC(detail));
}

void pw_req_cancel(void)
{
    if (G.active)
        get_end(PW_CANCELLED, SRC(status), 0);
}

/* The host can't take more now. 60 s of that with no ACK and no USB
 * reading ends the GET with HOST. */
static void get_blocked(uint32_t now)
{
    if (s_oq_drained != G.drained_seen && G.active == 1 && G.unacked < G.window) {
        G.drained_seen = s_oq_drained;      /* it is reading USB: progress */
        G.blocked = 0;
    }
    if (!G.blocked) {
        G.blocked = 1;
        G.blocked_since = now;
    }
    if (!G.tnfs)
        pw_fetch_hold(&F, now);
    if (pw_since(now, G.blocked_since) >= PW_HOST_TIMEOUT_MS)
        get_end(PW_HOST, SRC(status), 0);
}

static void get_poll(uint32_t now)
{
    static uint8_t buf[PW_MAX_PAYLOAD];
    if (!G.active)
        return;
    int st = src_poll(now);
    while (G.active == 2 && !G.tnfs && G.shown_redirects < F.redirects) {
        G.shown_redirects = F.redirects;
        pw_text_get_redirect(F.redirects, &F.url);
    }
    if (st == PW_F_DONE) {
        get_end(SRC(result), SRC(status), SRC(detail));
        return;
    }
    if (st != PW_F_BODY)
        return;
    if (!G.head_sent) {
        if (G.active == 1) {
            uint8_t p[7];
            int64_t flen = SRC(length);
            uint32_t len = (flen < 0 || flen >= 0xFFFFFFFFLL) ? 0xFFFFFFFFu : (uint32_t)flen;
            put16(p, (uint16_t)SRC(status));
            put32(p + 2, len);
            p[6] = SRC(redirects);
            if (send_frame(PW_R_HEAD, G.tag, p, 7))
                return;                     /* no room yet: try again */
        } else {
            pw_text_get_head(SRC(status), SRC(length));
        }
        G.head_sent = 1;
        G.t_head = now;
        G.last_data = now;
        if (SRC(status) != 200) {
            get_end(PW_HTTP, SRC(status), 0);
            return;
        }
    }
    for (int i = 0; i < 8 && G.active; i++) {
        size_t n = PW_MAX_PAYLOAD;
        if (G.active == 1) {
            uint32_t credit = G.window - G.unacked;
            size_t room = oq_room();
            room = room > 7 + OUT_RESERVE ? room - 7 - OUT_RESERVE : 0;
            if (credit < n)
                n = credit;
            if (room < n)
                n = room;
        }
        if (n == 0) {
            get_blocked(now);
            return;
        }
        G.blocked = 0;
        int got = src_read(buf, n, now);
        if (got > 0) {
            if (G.active == 1) {
                send_frame(PW_R_DATA, G.tag, buf, (uint16_t)got);
                G.unacked += (uint32_t)got;
                s_data_total += (uint64_t)got;
            } else {
                pw_sha256_update(&G.sha, buf, (size_t)got);
            }
            G.sent += (uint64_t)got;
            G.last_data = now;
        } else if (got == 0) {
            return;
        } else {
            get_end(SRC(result), SRC(status), SRC(detail));
            return;
        }
    }
}

uint64_t pw_data_sent_total(void)
{
    return s_data_total;
}

/* ------------------------------------------------------------------ */
/* requests */

void pw_req_scan(pw_who_t w)
{
    if (S.running && !S.has_owner) {
        S.who = w;                      /* setup's scan runs: its list is this one's too */
        S.has_owner = 1;
        return;
    }
    if (G.active || W.req || W.state == PW_ST_JOINING || S.running || pw_send_on()) {
        busy(w, PW_T_SCAN);
        return;
    }
    S.count = 0;
    S.who = w;
    S.has_owner = 1;
    S.start = plat_ms();
    S.running = 1;
    if (plat_wifi_scan_start()) {
        plat_log("scan: the chip didn't start a scan");
        scan_finish();
    }
}

int pw_scan_running(void)
{
    return S.running;
}

int pw_scan_for_setup(void)
{
    if (S.running) {
        S.for_setup = 1;
        return 1;
    }
    if (G.active || W.req || W.state == PW_ST_JOINING)
        return 0;
    S.count = 0;
    S.has_owner = 0;
    S.for_setup = 1;
    S.start = plat_ms();
    S.running = 1;
    if (plat_wifi_scan_start()) {
        plat_log("scan: the chip didn't start a scan");
        scan_finish();
    }
    return 1;
}

void pw_req_join(pw_who_t w, const uint8_t *ssid, int ssid_len, const uint8_t *pw, int pw_len, int save)
{
    if (G.active || W.req || pw_send_on()) {
        busy(w, PW_T_JOIN);
        return;
    }
    W.req_who = w;
    if (ssid_len < 1 || ssid_len > 32 || pw_len > 63) {
        W.req = 1;
        join_reply(PW_RS_BAD_REQUEST);
        return;
    }
    W.req = 1;
    W.req_save = (uint8_t)save;
    pw_creds_t c;
    memset(&c, 0, sizeof c);
    c.ssid_len = (uint8_t)ssid_len;
    memcpy(c.ssid, ssid, (size_t)ssid_len);
    c.pw_len = (uint8_t)pw_len;
    memcpy(c.pw, pw, (size_t)pw_len);
    char line[64];
    snprintf(line, sizeof line, "wifi: join requested (%d byte name)%s", ssid_len, save ? ", save" : "");
    plat_log(line);
    if (S.running) {                /* join when the scan is over */
        if (W.join_active || W.state == PW_ST_ONLINE)
            plat_wifi_leave();
        W.join_active = 0;
        W.cur = c;
        W.state = PW_ST_JOINING;
        W.reason = PW_RS_OK;
        W.pending = 1;
        return;
    }
    join_begin(&c, plat_ms());
}

int pw_busy_for_send(void)
{
    return G.active || W.req || S.running || pw_setup_on();
}

void pw_req_forget(pw_who_t w)
{
    if (G.active || W.req || pw_send_on()) {
        busy(w, PW_T_FORGET);
        return;
    }
    plat_wifi_leave();
    W.join_active = 0;
    W.pending = 0;
    if (plat_creds_erase())
        plat_log("wifi: couldn't erase the saved network");
    W.has_saved = 0;
    memset(&W.saved, 0, sizeof W.saved);
    memset(&W.cur, 0, sizeof W.cur);
    memset(W.ip, 0, 4);
    W.state = PW_ST_NONE;
    W.reason = PW_RS_OK;
    if (w.text) {
        pw_text_forget_done();
    } else {
        uint8_t r = 0;
        send_frame(PW_R_FORGET, w.tag, &r, 1);
    }
}

static void on_frame(void *ctx, uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n)
{
    (void)ctx;
    pw_who_t w = { 0, tag, 0 };
    plat_log_frame(0, type, tag, n);
    pw_send_heard(plat_ms());
    switch (type) {
    case PW_T_HELLO: {
        /* protocol 2: the payload may be one byte, the host's newest
         * protocol. An empty HELLO is a protocol 1 host: it gets 1. */
        if (n > 1 || (n && (pw_opt_protocol1 || p[0] == 0))) {
            send_error(tag, PW_ERR_PAYLOAD, type);
            break;
        }
        const char *ver = pw_opt_version ? pw_opt_version : PW_FW_VERSION;
        uint8_t r[64];
        size_t k = 0;
        r[k++] = 'P';
        r[k++] = 'W';
        r[k++] = (uint8_t)(n == 0 ? 1 : p[0] < PW_PROTOCOL ? p[0] : PW_PROTOCOL);
        put16(r + k, PW_MAX_PAYLOAD);
        k += 2;
        r[k++] = (uint8_t)strlen(ver);
        memcpy(r + k, ver, strlen(ver));
        k += strlen(ver);
        r[k++] = (uint8_t)strlen(PW_BOARD);
        memcpy(r + k, PW_BOARD, strlen(PW_BOARD));
        k += strlen(PW_BOARD);
        if (!pw_opt_protocol1) {
            put16(r + k, pw_features());
            k += 2;
        }
        send_frame(PW_R_HELLO, tag, r, (uint16_t)k);
        break;
    }
    case PW_T_STATUS: {
        if (n) {
            send_error(tag, PW_ERR_PAYLOAD, type);
            break;
        }
        pw_status_t s;
        uint8_t r[48];
        pw_status_get(&s);
        send_frame(PW_R_STATUS, tag, r, (uint16_t)status_block(r, &s));
        break;
    }
    case PW_T_SCAN:
        if (n)
            send_error(tag, PW_ERR_PAYLOAD, type);
        else
            pw_req_scan(w);
        break;
    case PW_T_JOIN: {
        /* flags, SSID string, password string */
        if (n < 3 || 2u + p[1] >= n || 3u + p[1] + p[2 + p[1]] != n) {
            send_error(tag, PW_ERR_PAYLOAD, type);
            break;
        }
        int sl = p[1];
        int pl = p[2 + sl];
        pw_req_join(w, p + 2, sl, p + 3 + sl, pl, p[0] & 1);
        break;
    }
    case PW_T_FORGET:
        if (n)
            send_error(tag, PW_ERR_PAYLOAD, type);
        else
            pw_req_forget(w);
        break;
    case PW_T_GET: {
        if (n < 6 || 6u + (uint16_t)(p[4] | p[5] << 8) != n || get32(p) < 1024) {
            send_error(tag, PW_ERR_PAYLOAD, type);
            break;
        }
        pw_req_get(w, get32(p), (const char *)p + 6, (size_t)(n - 6));
        break;
    }
    case PW_T_ACK:
        if (n != 4) {
            send_error(tag, PW_ERR_PAYLOAD, type);
            break;
        }
        if (G.active == 1) {
            uint32_t k = get32(p);
            G.unacked -= k > G.unacked ? G.unacked : k;
            G.blocked = 0;
        }
        break;
    case PW_T_CANCEL:
        if (n)
            send_error(tag, PW_ERR_PAYLOAD, type);
        else
            pw_req_cancel();
        break;
    case PW_T_SETUP:
    case PW_T_SETUP_STOP:
    case PW_T_BOOTSEL:
        if (!pw_has(type == PW_T_BOOTSEL ? PW_FEAT_BOOTSEL : PW_FEAT_SETUP))
            send_error(tag, PW_ERR_UNKNOWN, type);
        else if (type == PW_T_BOOTSEL ? (n != 8 || memcmp(p, PW_BOOTSEL_MAGIC, 8) != 0) : n != 0)
            send_error(tag, PW_ERR_PAYLOAD, type);
        else if (type == PW_T_SETUP && pw_send_on())
            send_error(tag, PW_ERR_BUSY, type);
        else if (type == PW_T_SETUP) {
            pw_print_off();
            pw_setup_start(w);
        }
        else if (type == PW_T_SETUP_STOP)
            pw_setup_stop(w);
        else
            pw_req_bootsel(w);
        break;
    case PW_T_WIFI_INFO:
        if (!pw_has(PW_FEAT_WIFI_INFO)) {
            send_error(tag, PW_ERR_UNKNOWN, type);
        } else if (n) {
            send_error(tag, PW_ERR_PAYLOAD, type);
        } else {
            uint8_t r[PW_WIFI_INFO_LEN];
            pw_wifi_info(r);
            send_frame(PW_R_WIFI_INFO, tag, r, PW_WIFI_INFO_LEN);
        }
        break;
    case PW_T_POWER_SAVE:
        if (!pw_has(PW_FEAT_POWER)) {
            send_error(tag, PW_ERR_UNKNOWN, type);
        } else if (n != 1 || p[0] > 1) {
            send_error(tag, PW_ERR_PAYLOAD, type);
        } else {
            uint8_t r[2];
            r[0] = (uint8_t)pw_power_save(p[0]);
            r[1] = s_power_save;
            send_frame(PW_R_POWER_SAVE, tag, r, 2);
        }
        break;
    case PW_T_SEND_START:
        if (pw_has(PW_FEAT_SEND))
            pw_print_off();             /* (they share mDNS's socket) */
        /* fall through */
    case PW_T_SEND_STOP:
    case PW_T_SEND_INFO:
    case PW_T_SEND_ANSWER:
    case PW_T_SEND_ACK:
    case PW_T_SEND_FILE:
    case PW_T_SEND_DATA:
        if (!pw_has(PW_FEAT_SEND))
            send_error(tag, PW_ERR_UNKNOWN, type);
        else
            pw_send_request(type, tag, p, n);
        break;
    case PW_T_PRINT_FIND:
    case PW_T_PRINT_OPEN:
    case PW_T_PRINT_JOB:
    case PW_T_PRINT_DATA:
    case PW_T_PRINT_END:
    case PW_T_PRINT_STATUS:
    case PW_T_PRINT_STOP:
        if (!pw_has(PW_FEAT_PRINT))
            send_error(tag, PW_ERR_UNKNOWN, type);
        else
            pw_print_request(type, tag, p, n);
        break;
    default:
        if (type >= 0x10 && type <= 0x1F && !pw_opt_protocol1 && pw_fuji_request(type, tag, p, n))
            break;
        /* only requests get an answer, so two adapters (or an echo)
         * can't talk to each other forever */
        if (type >= 0x01 && type <= 0x3F)
            send_error(tag, PW_ERR_UNKNOWN, type);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* BOOTSEL: the answer goes out, then the adapter restarts in the USB
 * bootloader, for the cart (or a computer) to write a new UF2 to it */

static uint8_t s_bootsel;
static uint32_t s_bootsel_at;

void pw_req_bootsel(pw_who_t w)
{
    plat_log("bootsel: restarting in the USB bootloader");
    if (w.text) {
        pw_out_text("restarting in the USB bootloader: a drive called RP2350 comes up\r\n");
    } else {
        uint8_t r = 0;
        send_frame(PW_R_BOOTSEL, w.tag, &r, 1);
    }
    s_bootsel = 1;
    s_bootsel_at = plat_ms();
}

static void bootsel_poll(uint32_t now)
{
    /* when the answer has gone (or after half a second regardless) */
    if (s_bootsel && ((s_oq_len == 0 && pw_since(now, s_bootsel_at) >= 50) ||
                      pw_since(now, s_bootsel_at) >= 500)) {
        s_bootsel = 0;
        pw_send_off("bootsel");
        pw_print_off();
        pw_setup_reset();
        plat_bootsel();
    }
}

uint16_t pw_features(void)
{
    return (uint16_t)((PW_FEATURES & pw_opt_features) | (plat_radio_missing() ? PW_FEAT_NO_RADIO : 0));
}

int pw_has(uint16_t feature)
{
    return !pw_opt_protocol1 && (PW_FEATURES & pw_opt_features & feature) == feature;
}

static void on_byte(void *ctx, uint8_t b)
{
    (void)ctx;
    pw_text_byte(b);
}

/* ------------------------------------------------------------------ */
/* LED */

static int s_led = -1;

static void led_poll(uint32_t now)
{
    int on;
    switch (W.state) {
    case PW_ST_NONE:
        on = (now % 1000) < 500;
        break;
    case PW_ST_JOINING:
        on = (now % 200) < 100;
        break;
    case PW_ST_ONLINE:
        on = 1;
        if ((G.active && pw_since(now, G.last_data) < 250) || pw_send_moving(now) || pw_print_moving(now))
            on = (now % 180) >= 60;         /* flicker while bytes move */
        break;
    default: {                              /* OFFLINE: two short blinks */
        uint32_t t = now % 2000;
        on = t < 100 || (t >= 250 && t < 350);
        break;
    }
    }
    if (on != s_led) {
        s_led = on;
        plat_led(on);
    }
}

/* ------------------------------------------------------------------ */

static pw_dec_t s_dec;

static void clear_io(void)
{
    pw_dec_init(&s_dec, on_frame, on_byte, NULL);
    s_oq_head = s_oq_len = 0;
    pw_text_init();
}

void pw_start(void)
{
    uint32_t now = plat_ms();
    memset(&W, 0, sizeof W);
    memset(&S, 0, sizeof S);
    memset(&G, 0, sizeof G);
    clear_io();
    pw_send_off(NULL);
    pw_print_off();
    pw_setup_reset();
    s_bootsel = 0;
    pw_fuji_init();
    s_led = -1;
    if (pw_tls_init())
        plat_log("tls: setup failed");
    uint8_t rec[PW_CREDS_REC];
    if (plat_creds_load(rec, PW_CREDS_REC) == 0 && pw_creds_unpack(&W.saved, rec))
        W.has_saved = 1;
    plat_log(W.has_saved ? "start: a network is saved, joining it" : "start: no network saved");
    W.state = PW_ST_NONE;
    if (plat_radio_missing()) {
        plat_log("start: no Wi-Fi chip answered (a Pico 2, not a Pico 2 W?)");
        W.reason = PW_RS_CHIP;
    }
    if (W.has_saved)
        join_begin(&W.saved, now);
    status_fill(&W.last_ev, 0);
    led_poll(now);
}

void pw_host_reset(void)
{
    if (G.active) {
        plat_log("get: stopped, the host went away");
        src_stop();
        G.active = 0;
    }
    pw_send_off("the host went away");
    pw_print_off();
    pw_setup_host_gone();
    pw_fuji_reset();
    if (!s_power_save && pw_power_save(1))
        s_power_save = 1;           /* (the chip said no: it's at its default after a restart anyway) */
    clear_io();
}

void pw_stop(void)
{
    pw_host_reset();
    if (S.running)
        S.running = 0;
    W.req = 0;
    W.pending = 0;
    W.join_active = 0;
    plat_wifi_leave();
}

void pw_poll(void)
{
    static uint8_t in[256];
    uint32_t now = plat_ms();
    for (int i = 0; i < 8; i++) {
        int n = plat_usb_read(in, (int)sizeof in);
        if (n <= 0)
            break;
        pw_dec_feed(&s_dec, in, (size_t)n, now);
    }
    pw_dec_tick(&s_dec, now, PW_FRAME_TIMEOUT_MS);
    scan_poll(now);
    wifi_poll(now);
    get_poll(now);
    pw_setup_poll(now);
    pw_send_poll(now);
    pw_print_poll(now);
    pw_fuji_poll(now);
    report_changes();
    oq_drain();
    bootsel_poll(now);
    led_poll(now);
}

/* ------------------------------------------------------------------ */

const char *pw_result_name(int r)
{
    static const char *const names[] = {
        "OK", "NO_WIFI", "BAD_URL", "DNS", "CONNECT", "TLS", "CERT", "HTTP",
        "REDIRECT", "TIMEOUT", "CUT", "HOST", "CANCELLED", "MEMORY", "TNFS"
    };
    return (r >= 0 && r < (int)(sizeof names / sizeof names[0])) ? names[r] : "?";
}

const char *pw_reason_name(int r)
{
    static const char *const names[] = {
        "OK", "NOT_FOUND", "PASSWORD", "NO_ADDRESS", "TIMEOUT", "LOST", "CHIP", "BAD_REQUEST"
    };
    return (r >= 0 && r < (int)(sizeof names / sizeof names[0])) ? names[r] : "?";
}

const char *pw_state_name(int s)
{
    static const char *const names[] = { "NONE", "JOINING", "ONLINE", "OFFLINE" };
    return (s >= 0 && s < (int)(sizeof names / sizeof names[0])) ? names[s] : "?";
}
