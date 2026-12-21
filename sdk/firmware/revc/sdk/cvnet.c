// cvnet.c -- see cvnet.h. The cart's side of Parrot Wi-Fi's protocol
// (PROTOCOL.md in the parrot-wifi repository): frames over the adapter's
// serial port (cvnet_pvt.h), one request at a time, a fetch's body to the
// plugin or into a file on the card, with its SHA-256.
//
// Portable C: the cart builds it with the port in cvusb_net.c and the
// RP2350's SHA-256 block (CVNET_HW_SHA, pico_sha256); the kit's models
// build it with their own port and the software SHA-256 below.
#include "cvnet.h"

#include <string.h>

#include "pico/time.h"

#include "cvnet_pvt.h"

#if CVNET_HW_SHA
#include "pico/sha256.h"
#endif

#define SOF         0xA5
#define PAYLOAD_MAX 1024
#define WINDOW      4096u               // body bytes the adapter may send before an ACK
#define ACK_AT      1024u               // ACK once this much has been dealt with
#define URL_MAX     1000
#define NETS_MAX    24
#define DATA_BUDGET 4096u               // body bytes dealt with in one cvnet_poll()

enum { T_HELLO = 1, T_STATUS, T_SCAN, T_JOIN, T_FORGET, T_GET, T_ACK, T_CANCEL };
enum { R_HELLO = 0x81, R_STATUS, R_SCAN, R_JOIN, R_FORGET, R_HEAD, R_DATA, R_END, R_EVENT = 0xC2, R_ERROR = 0xFF };
// protocol 2 (PROTOCOL.md "Protocol 2", "Setup", "BOOTSEL")
enum { T_SETUP = 0x09, T_SETUP_STOP = 0x0A, T_BOOTSEL = 0x0B };
enum { R_SETUP = 0x89, R_SETUP_STOP = 0x8A, R_BOOTSEL = 0x8B, R_SETUP_EVENT = 0xC3 };
#define PROTOCOL    2                   // the newest cvnet.c speaks
#define E_PAYLOAD   2                   // ERROR's bad payload

// the times, in microseconds
#define HELLO_EVERY   500000u           // HELLO again, until it answers
#define HELLO_TRIES   20                // then it isn't an adapter (until it's plugged in again)
#define STATUS_EVERY  3000000u          // STATUS when nothing else is going on
#define SILENT_MAX    10000000u         // asked and nothing back: the adapter is gone (asked again)
#define SCAN_MAX      15000000u
#define JOIN_MAX      45000000u
#define FORGET_MAX    5000000u
#define SETUP_MAX     10000000u
#define GET_IDLE_MAX  45000000u         // a fetch with nothing coming (the adapter's own limit is 30 s)

// ---- SHA-256 ------------------------------------------------------------------------------
#if CVNET_HW_SHA
static pico_sha256_state_t sha_hw;
static bool sha_on;

static bool sha_start(void) {
    if (sha_on) pico_sha256_finish(&sha_hw, NULL);
    sha_on = false;
    for (int k = 0; k < 100; k++) {             // (the block is shared: wait a moment for it)
        if (pico_sha256_try_start(&sha_hw, SHA256_BIG_ENDIAN, false) == PICO_OK) return sha_on = true;
        busy_wait_us_32(100);
    }
    return false;
}
static void sha_add(const uint8_t *d, uint32_t n) { if (sha_on) pico_sha256_update(&sha_hw, d, n); }
static void sha_end(uint8_t out[32]) {
    if (!sha_on) return;
    sha_on = false;
    if (!out) {
        pico_sha256_finish(&sha_hw, NULL);
        return;
    }
    sha256_result_t r;
    pico_sha256_finish(&sha_hw, &r);
    memcpy(out, r.bytes, 32);
}
#else
static struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    uint32_t fill;
} sha_sw;

static const uint32_t sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(const uint8_t *p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = sha_sw.h[0], b = sha_sw.h[1], c = sha_sw.h[2], d = sha_sw.h[3];
    e = sha_sw.h[4], f = sha_sw.h[5], g = sha_sw.h[6], h = sha_sw.h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + sha_k[i] + w[i];
        const uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    sha_sw.h[0] += a, sha_sw.h[1] += b, sha_sw.h[2] += c, sha_sw.h[3] += d;
    sha_sw.h[4] += e, sha_sw.h[5] += f, sha_sw.h[6] += g, sha_sw.h[7] += h;
}

static bool sha_on;

static bool sha_start(void) {
    static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(sha_sw.h, h0, sizeof h0);
    sha_sw.len = 0;
    sha_sw.fill = 0;
    return sha_on = true;
}

static void sha_feed(const uint8_t *d, uint32_t n) {
    sha_sw.len += n;
    while (n) {
        uint32_t m = 64 - sha_sw.fill;
        if (m > n) m = n;
        memcpy(sha_sw.buf + sha_sw.fill, d, m);
        sha_sw.fill += m, d += m, n -= m;
        if (sha_sw.fill == 64) {
            sha_block(sha_sw.buf);
            sha_sw.fill = 0;
        }
    }
}

static void sha_add(const uint8_t *d, uint32_t n) { if (sha_on) sha_feed(d, n); }

static void sha_end(uint8_t out[32]) {
    if (!sha_on) return;
    sha_on = false;
    if (!out) return;
    const uint64_t bits = sha_sw.len * 8;
    uint8_t pad = 0x80;
    sha_feed(&pad, 1);
    pad = 0;
    while (sha_sw.fill != 56) sha_feed(&pad, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_feed(len, 8);
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(sha_sw.h[i] >> (24 - 8 * k));
}
#endif

// ---- the state ----------------------------------------------------------------------------
static struct {
    uint32_t port;                      // cvnet_port_id() as last seen
    uint8_t adapter;                    // A_*
    uint8_t hello_tries, hello_tag, status_tag, next_tag;
    uint32_t hello_at, status_at, heard_at, asked_at;   // asked_at: 0 when nothing is owed
    char version[17];
    uint8_t protocol;                   // the adapter's: 1 or 2
    bool hello_v1;                      // it said bad payload to HELLO [2]: an empty HELLO now
    uint16_t features;
    cvnet_setup_t setup;
    cvnet_wifi_t wifi;
    // the frame coming in: in_have bytes of it, from its SOF
    uint16_t in_have;
    uint8_t in[5 + PAYLOAD_MAX + 2];
    // the request
    int result;
    cvnet_job_t job;
    uint8_t tag;                        // the request's, 0 when none runs
    uint32_t deadline_us, since;        // its limit: since when, how long
    uint8_t out[5 + PAYLOAD_MAX + 2];   // its frame, while the port has no room for it
    uint16_t out_len;
    uint32_t unacked;                   // body bytes dealt with and not yet acknowledged
    uint32_t budget;
    cvnet_net_t nets[NETS_MAX];
    uint8_t nnets;
    cvnet_sink_t fn;
    void *ctx;
    uint32_t max;
#if CVNET_CARD
    fs_t *fs;
    char dir[128];
    uint16_t name[64];
    int nname;
    uint32_t size;
    bool check_sha;
    uint8_t want[32];
    uint32_t fill, sec, nsec;           // the sector being filled; next to write; sectors read back
    uint8_t buf[512];
#endif
} n;

enum { A_NONE, A_HELLO, A_READY, A_NOT_ONE };

// ---- frames -------------------------------------------------------------------------------
static uint16_t crc16(const uint8_t *p, uint32_t len) {
    uint16_t c = 0xFFFF;
    while (len--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

static uint32_t now(void) { return time_us_32(); }

static uint8_t new_tag(void) {
    if (++n.next_tag == 0) n.next_tag = 1;
    return n.next_tag;
}

// a frame into buf (room for 5 + len + 2): its length
static uint16_t frame(uint8_t *buf, uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    buf[0] = SOF;
    buf[1] = type;
    buf[2] = tag;
    buf[3] = (uint8_t)len;
    buf[4] = (uint8_t)(len >> 8);
    if (len) memcpy(buf + 5, p, len);
    const uint16_t c = crc16(buf + 1, 4u + len);
    buf[5 + len] = (uint8_t)c;
    buf[6 + len] = (uint8_t)(c >> 8);
    return (uint16_t)(7 + len);
}

// a short frame now, if the port has room
static bool send_now(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    uint8_t b[32];
    if (len > sizeof b - 7) return false;
    const uint16_t k = frame(b, type, tag, p, len);
    return cvnet_port_write(b, k);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}
static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

// a string of the payload (length byte first) into s (room for max+1), '?' outside ASCII: bytes used, 0 if short
static int get_str(const uint8_t *p, int left, char *s, int max) {
    if (left < 1 || p[0] + 1 > left) return 0;
    int k = p[0] < max ? p[0] : max;
    for (int i = 0; i < k; i++) s[i] = p[1 + i] >= 32 && p[1 + i] < 127 ? (char)p[1 + i] : '?';
    s[k] = 0;
    return 1 + p[0];
}

// ---- the request's end --------------------------------------------------------------------
#if CVNET_CARD
static void file_drop(void) {
    if (n.fs && n.nname) fs_delete(n.fs, n.dir, n.name, n.nname);
    n.nname = 0;
}
#endif

static void finish(int result) {
    if (!n.tag && n.result != CVNET_BUSY) return;
    const bool fetch = n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE;
    if (fetch) sha_end(result == CVNET_OK ? n.job.sha256 : NULL);
#if CVNET_CARD
    if (n.job.kind == CVNET_JOB_FILE && result != CVNET_OK) file_drop();
    n.nname = 0;
#endif
    n.result = result;
    n.tag = 0;
    n.out_len = 0;
    n.deadline_us = 0;
    n.fn = NULL;
}

// a fetch the cart stops: CANCEL, and it ends now (the adapter's END for it is then ignored)
static void stop_fetch(int result) {
    send_now(T_CANCEL, new_tag(), NULL, 0);
    finish(result);
}

// ---- the replies --------------------------------------------------------------------------
static void status_block(const uint8_t *p, int left) {
    if (left < 9) return;
    cvnet_wifi_t w;
    memset(&w, 0, sizeof w);
    w.state = p[0];
    w.why = p[1];
    w.rssi = (int8_t)p[2];
    w.saved = p[3] != 0;
    memcpy(w.ip, p + 4, 4);
    get_str(p + 8, left - 8, w.ssid, 32);
    n.wifi = w;
}

#if CVNET_CARD
// the body into the file: a sector at a time
static bool file_data(const uint8_t *d, uint32_t len) {
    while (len) {
        uint32_t m = 512 - n.fill;
        if (m > len) m = len;
        memcpy(n.buf + n.fill, d, m);
        n.fill += m, d += m, len -= m;
        if (n.fill == 512) {
            if (fs_write_sec(n.fs, n.sec, n.buf) != FS_OK) return false;
            n.sec++;
            n.fill = 0;
        }
    }
    return true;
}
#endif

static void got_data(const uint8_t *d, uint16_t len) {
    if (n.job.kind != CVNET_JOB_GET && n.job.kind != CVNET_JOB_FILE) return;
    n.job.phase = CVNET_PHASE_RECEIVING;
    if (n.job.kind == CVNET_JOB_GET) {
        if (n.job.got + len > n.max) { stop_fetch(CVNET_E_TOO_BIG); return; }
        sha_add(d, len);
        n.job.got += len;
        if (n.fn && !n.fn(n.ctx, d, len)) { stop_fetch(CVNET_E_STOPPED); return; }
    }
#if CVNET_CARD
    else {
        if (n.job.got + len > n.size) { stop_fetch(CVNET_E_SIZE); return; }
        sha_add(d, len);
        n.job.got += len;
        if (!file_data(d, len)) { stop_fetch(CVNET_E_CARD); return; }
    }
#endif
    n.unacked += len;
    n.since = now();
}

static void got_end(const uint8_t *p, uint16_t len) {
    if (len < 11) { finish(CVNET_E_ADAPTER); return; }
    n.job.why = p[0];
    n.job.http = get16(p + 1);
    n.job.detail = (int32_t)get32(p + 7);
    if (p[0] != CVNET_GET_OK) { finish(CVNET_E_ADAPTER); return; }
    if (get32(p + 3) != n.job.got) { finish(CVNET_E_SIZE); return; }    // (sent, not all here: can't be)
#if CVNET_CARD
    if (n.job.kind == CVNET_JOB_FILE) {
        if (n.job.got != n.size) { finish(CVNET_E_SIZE); return; }
        if (n.fill) {                                               // the last sector, the rest zeros
            memset(n.buf + n.fill, 0, 512 - n.fill);
            if (fs_write_sec(n.fs, n.sec, n.buf) != FS_OK) { finish(CVNET_E_CARD); return; }
        }
        sha_end(n.job.sha256);
        if (n.check_sha && memcmp(n.job.sha256, n.want, 32)) { finish(CVNET_E_SHA); return; }
        if (!sha_start()) { finish(CVNET_E_CARD); return; }
        n.job.phase = CVNET_PHASE_CHECKING;                         // and read it back (check_file)
        n.job.got = 0;
        n.nsec = 0;
        n.since = now();
        n.deadline_us = 0;
        return;
    }
#endif
    finish(CVNET_OK);
}

#if CVNET_CARD
// a few sectors of the file read back each pass, hashed; at the end, the body's hash again?
static void check_file(void) {
    for (int k = 0; k < 8 && n.job.got < n.size; k++) {
        const uint32_t lba = fs_lba(n.fs, n.nsec);
        if (!lba || !n.fs->read(lba, n.buf)) { finish(CVNET_E_CARD); return; }
        uint32_t m = n.size - n.job.got;
        if (m > 512) m = 512;
        sha_add(n.buf, m);
        n.job.got += m;
        n.nsec++;
    }
    if (n.job.got < n.size) return;
    uint8_t back[32];
    sha_end(back);
    if (memcmp(back, n.job.sha256, 32)) { finish(CVNET_E_CARD); return; }
    finish(CVNET_OK);
}
#endif

// SETUP's reply and the SETUP event
static void setup_reply(const uint8_t *p, int left) {
    if (left < 4) return;
    int at = 1, used;
    if (!(used = get_str(p + at, left - at, n.setup.network, 32))) return;
    at += used;
    if (!(used = get_str(p + at, left - at, n.setup.password, 12))) return;
    at += used;
    get_str(p + at, left - at, n.setup.page, 23);
}

static void setup_event(const uint8_t *p, int left) {
    if (left < 4) return;
    n.setup.phase = p[0];
    n.setup.why = p[1];
    n.setup.phones = p[2];
    if (p[3]) get_str(p + 3, left - 3, n.setup.ssid, 32);
    if (p[0] == CVNET_SETUP_OFF) {
        n.setup.network[0] = 0;
        n.setup.password[0] = 0;
    }
}

static void got_frame(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    n.heard_at = now();
    n.asked_at = 0;
    if (type == R_EVENT) { status_block(p, len); return; }
    if (type == R_SETUP_EVENT) { setup_event(p, len); return; }
    if (type == R_HELLO && tag == n.hello_tag && n.adapter == A_HELLO) {
        if (len < 6 || p[0] != 'P' || p[1] != 'W' || p[2] < 1 || p[2] > PROTOCOL) return;
        const int used = get_str(p + 5, len - 5, n.version, 16);
        n.protocol = p[2];
        n.features = 0;
        if (used && 5 + used < len) {                   // the board, then (protocol 2) the features
            const int board = 1 + p[5 + used];
            if (p[2] >= 2 && 5 + used + board + 2 <= len) n.features = get16(p + 5 + used + board);
        }
        n.adapter = A_READY;
        n.status_at = now() - STATUS_EVERY;     // its status, next
        return;
    }
    if (type == R_ERROR && tag == n.hello_tag && n.adapter == A_HELLO) {
        // HELLO [2] to a protocol 1 adapter: ask as protocol 1 does, at once
        if (len >= 2 && p[0] == E_PAYLOAD && p[1] == T_HELLO && !n.hello_v1) {
            n.hello_v1 = true;
            n.hello_at = now() - HELLO_EVERY;
        }
        return;
    }
    if (type == R_STATUS && tag == n.status_tag) {
        n.status_tag = 0;
        { status_block(p, len); return; }
    }
    if (!n.tag || tag != n.tag) return;            // not the request's (a late one)
    n.since = now();
    switch (type) {
    case R_SCAN: {
        if (n.job.kind != CVNET_JOB_SCAN || len < 1) { finish(CVNET_E_ADAPTER); return; }
        int at = 1;
        n.nnets = 0;
        for (int i = 0; i < p[0] && n.nnets < NETS_MAX && at + 4 <= len; i++) {
            cvnet_net_t *e = &n.nets[n.nnets];
            e->rssi = (int8_t)p[at];
            e->secure = p[at + 1] != 0;
            e->channel = p[at + 2];
            const int used = get_str(p + at + 3, len - at - 3, e->ssid, 32);
            if (!used) break;
            at += 3 + used;
            n.nnets++;
        }
        { finish(CVNET_OK); return; }
    }
    case R_JOIN:
        if (len >= 1) status_block(p + 1, len - 1);
        n.job.why = len >= 1 ? p[0] : CVNET_WHY_CHIP;
        { finish(n.job.why == CVNET_WHY_OK ? CVNET_OK : CVNET_E_ADAPTER); return; }
    case R_FORGET:
        n.wifi.state = CVNET_WIFI_NONE;                 // (and its status, next, for the rest)
        n.wifi.saved = false;
        n.status_at = now() - STATUS_EVERY;
        { finish(CVNET_OK); return; }
    case R_HEAD:
        if (len < 7) { finish(CVNET_E_ADAPTER); return; }
        n.job.http = get16(p);
        n.job.length = get32(p + 2);
        n.job.phase = CVNET_PHASE_RECEIVING;
        if (n.job.length != CVNET_NO_LENGTH && n.job.http == 200) {
#if CVNET_CARD
            if (n.job.kind == CVNET_JOB_FILE && n.job.length != n.size) { stop_fetch(CVNET_E_SIZE); return; }
#endif
            if (n.job.kind == CVNET_JOB_GET && n.job.length > n.max) { stop_fetch(CVNET_E_TOO_BIG); return; }
        }
        return;
    case R_DATA:
        { got_data(p, len); return; }
    case R_END:
        { got_end(p, len); return; }
    case R_SETUP:
        if (n.job.kind != CVNET_JOB_SETUP || len < 1) { finish(CVNET_E_ADAPTER); return; }
        if (p[0] == 0) {
            setup_reply(p, len);
            if (n.setup.phase == CVNET_SETUP_OFF) n.setup.phase = CVNET_SETUP_WAITING;
        }
        { finish(p[0] == 0 ? CVNET_OK : p[0] == 1 ? CVNET_E_NO_RADIO : CVNET_E_ADAPTER); return; }
    case R_SETUP_STOP:
        n.setup.phase = CVNET_SETUP_OFF;
        n.setup.network[0] = 0;
        n.setup.password[0] = 0;
        { finish(CVNET_OK); return; }
    case R_BOOTSEL:
        { finish(CVNET_OK); return; }          // (and it goes away)
    case R_ERROR:
        { finish(len >= 1 && p[0] == 3 ? CVNET_E_BUSY : CVNET_E_ADAPTER); return; }
    default:
        return;
    }
}

// the bytes in n.in: frames out of them. A start that isn't a frame (a
// length over 1024, a bad CRC) loses only its SOF: the search goes on from
// the byte after it, so a real frame among the garbage is still found.
static void in_scan(void) {
    for (;;) {
        uint16_t k = 0;
        while (k < n.in_have && n.in[k] != SOF) k++;
        if (k) {
            memmove(n.in, n.in + k, n.in_have - k);
            n.in_have = (uint16_t)(n.in_have - k);
        }
        if (n.in_have < 5) return;
        const uint16_t len = get16(n.in + 3);
        uint16_t skip = 1;
        if (len <= PAYLOAD_MAX) {
            if (n.in_have < 7 + len) return;
            if (get16(n.in + 5 + len) == crc16(n.in + 1, 4u + len)) {
                if (n.in[1] == R_DATA) n.budget += len;
                got_frame(n.in[1], n.in[2], n.in + 5, len);
                skip = (uint16_t)(7 + len);
            }
        }
        memmove(n.in, n.in + skip, n.in_have - skip);
        n.in_have = (uint16_t)(n.in_have - skip);
    }
}

// bytes from the port into frames (n.in never fills: in_scan leaves less than a frame)
static void read_port(bool waiting) {
    uint8_t chunk[256];
    for (int turns = 0; turns < 16; turns++) {
        if (n.tag && (n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE) && n.budget >= DATA_BUDGET) return;
        const int got = cvnet_port_read(chunk, sizeof chunk, waiting && turns == 0);
        if (got <= 0) return;
        for (int i = 0; i < got; i++) {
            n.in[n.in_have++] = chunk[i];
            if (n.in_have >= 5) in_scan();
            else if (n.in[0] != SOF) n.in_have = 0;
        }
    }
}

// ---- the adapter --------------------------------------------------------------------------
static void lost(void) {
    if (n.tag || n.result == CVNET_BUSY) finish(CVNET_E_LOST);
    n.adapter = A_NONE;
    n.in_have = 0;
    n.version[0] = 0;
    n.protocol = 0;
    n.features = 0;
    n.hello_v1 = false;
    memset(&n.setup, 0, sizeof n.setup);
    memset(&n.wifi, 0, sizeof n.wifi);
    n.status_tag = 0;
    n.asked_at = 0;
}

static uint16_t link_mounts, link_umounts;          // (cvnet_link)

void cvnet_poll(void) {
    const uint32_t port = cvnet_port_id();
    if (port != n.port) {                               // plugged in, out, or another one
        if (n.port) link_umounts++;
        if (port) link_mounts++;
        lost();
        n.port = port;
        if (port) {
            n.adapter = A_HELLO;
            n.hello_tries = 0;
            n.hello_at = now() - HELLO_EVERY;
        }
    }
    if (!port) return;
    const uint32_t t = now();
    // ask who it is
    if (n.adapter == A_HELLO && t - n.hello_at >= HELLO_EVERY) {
        if (n.hello_tries++ >= HELLO_TRIES) {
            n.adapter = A_NOT_ONE;
            return;
        }
        n.hello_tag = new_tag();
        static const uint8_t newest = PROTOCOL;
        if (send_now(T_HELLO, n.hello_tag, &newest, n.hello_v1 ? 0 : 1)) n.hello_at = t;
    }
    n.budget = 0;
    const bool fetching = n.tag && (n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE);
    read_port(n.tag != 0 || n.adapter == A_HELLO || n.status_tag != 0);
    if (n.adapter != A_READY) return;
    // the request's frame, once there's room for it
    if (n.tag && n.out_len && cvnet_port_write(n.out, n.out_len)) {
        n.out_len = 0;
        n.asked_at = now();
        n.since = now();
    }
    // the body dealt with: acknowledged
    if (fetching && n.tag && n.unacked >= ACK_AT) {
        uint8_t p[4];
        put32(p, n.unacked);
        if (send_now(T_ACK, n.tag, p, 4)) n.unacked = 0;
    }
#if CVNET_CARD
    if (n.tag && n.job.kind == CVNET_JOB_FILE && n.job.phase == CVNET_PHASE_CHECKING) check_file();
#endif
    const uint32_t t2 = now();
    if (n.tag && n.deadline_us && t2 - n.since > n.deadline_us) {
        if (fetching) stop_fetch(CVNET_E_TIMEOUT);
        else finish(CVNET_E_TIMEOUT);
    }
    // its status, now and then
    if (!n.tag && !n.status_tag && t2 - n.status_at >= STATUS_EVERY) {
        n.status_tag = new_tag();
        if (send_now(T_STATUS, n.status_tag, NULL, 0)) {
            n.status_at = t2;
            if (!n.asked_at) n.asked_at = t2;
        } else
            n.status_tag = 0;
    }
    if (n.status_tag && t2 - n.status_at > SILENT_MAX) n.status_tag = 0;
    // asked, and nothing at all for long: it is gone (or hung): ask who it is again
    if (n.asked_at && !n.tag && t2 - n.asked_at > SILENT_MAX && t2 - n.heard_at > SILENT_MAX) {
        lost();
        n.adapter = A_HELLO;
        n.hello_tries = 0;
        n.hello_at = t2 - HELLO_EVERY;
    }
}

bool cvnet_adapter(void) { return n.port && n.adapter == A_READY; }

void cvnet_link(cvnet_link_t *l) {
    l->port = cvnet_port_id();
    l->state = n.port ? (uint8_t)n.adapter : 0;
    l->hello_tries = n.hello_tries;
    l->hello_v1 = n.hello_v1;
    l->mounts = link_mounts;
    l->umounts = link_umounts;
}

const char *cvnet_adapter_version(void) { return cvnet_adapter() ? n.version : ""; }

bool cvnet_wifi(cvnet_wifi_t *w) {
    if (!cvnet_adapter()) {
        memset(w, 0, sizeof *w);
        return false;
    }
    *w = n.wifi;
    return true;
}

// ---- starting a request -------------------------------------------------------------------
static int start(uint8_t kind, uint8_t type, const uint8_t *p, uint16_t len, uint32_t limit) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.tag) return CVNET_E_BUSY;
    memset(&n.job, 0, sizeof n.job);
    n.job.kind = kind;
    n.job.length = CVNET_NO_LENGTH;
    n.tag = new_tag();
    n.out_len = frame(n.out, type, n.tag, p, len);
    n.result = CVNET_BUSY;
    n.since = now();
    n.deadline_us = limit;
    n.unacked = 0;
    if (cvnet_port_write(n.out, n.out_len)) {
        n.out_len = 0;
        n.asked_at = now();
    }
    return CVNET_BUSY;
}

int cvnet_scan(void) { return start(CVNET_JOB_SCAN, T_SCAN, NULL, 0, SCAN_MAX); }

int cvnet_scan_list(cvnet_net_t *nets, int max) {
    int k = n.nnets < max ? n.nnets : max;
    if (k > 0) memcpy(nets, n.nets, sizeof nets[0] * (size_t)k);
    return k > 0 ? k : 0;
}

int cvnet_join(const char *ssid, const char *password, bool save) {
    const size_t ls = ssid ? strlen(ssid) : 0, lp = password ? strlen(password) : 0;
    if (!ls || ls > 32 || lp > 63) return CVNET_E_ARG;
    uint8_t p[3 + 32 + 63];
    p[0] = save ? 1 : 0;
    p[1] = (uint8_t)ls;
    memcpy(p + 2, ssid, ls);
    p[2 + ls] = (uint8_t)lp;
    if (lp) memcpy(p + 3 + ls, password, lp);
    return start(CVNET_JOB_JOIN, T_JOIN, p, (uint16_t)(3 + ls + lp), JOIN_MAX);
}

int cvnet_forget(void) { return start(CVNET_JOB_FORGET, T_FORGET, NULL, 0, FORGET_MAX); }

static int start_get(uint8_t kind, const char *url) {
    const size_t lu = url ? strlen(url) : 0;
    if (!lu || lu > URL_MAX) return CVNET_E_ARG;
    uint8_t p[6 + URL_MAX];
    put32(p, WINDOW);
    p[4] = (uint8_t)lu;
    p[5] = (uint8_t)(lu >> 8);
    memcpy(p + 6, url, lu);
    if (!sha_start()) return CVNET_E_CARD;
    const int r = start(kind, T_GET, p, (uint16_t)(6 + lu), GET_IDLE_MAX);
    if (r != CVNET_BUSY) sha_end(NULL);
    return r;
}

int cvnet_get(const char *url, cvnet_sink_t fn, void *ctx, uint32_t max) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.tag) return CVNET_E_BUSY;
    const int r = start_get(CVNET_JOB_GET, url);
    if (r == CVNET_BUSY) {
        n.fn = fn;
        n.ctx = ctx;
        n.max = max;
    }
    return r;
}

#if CVNET_CARD
int cvnet_get_file(const char *url, fs_t *fs, const char *dir, const char *name, uint32_t size,
                   const uint8_t sha256[32]) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.tag) return CVNET_E_BUSY;
    const size_t ln = name ? strlen(name) : 0;
    if (!fs || !dir || strlen(dir) >= sizeof n.dir || !ln || ln > 64 || !size || !url || !*url || strlen(url) > URL_MAX)
        return CVNET_E_ARG;
    uint16_t nm[64];
    for (size_t i = 0; i < ln; i++) nm[i] = (uint8_t)name[i];
    fs_file_t f;
    bool made = false;
    int r = fs_create(fs, dir, nm, (int)ln, size, &f, &made);
    if (r == FS_OK && !made) return CVNET_E_EXISTS;
    if (r == FS_EFULL) return CVNET_E_FULL;
    if (r != FS_OK) return CVNET_E_CARD;
    n.fs = fs;
    strcpy(n.dir, dir);
    memcpy(n.name, nm, sizeof nm[0] * ln);
    n.nname = (int)ln;
    if (fs_open(fs, &f) != FS_OK) {
        file_drop();
        return CVNET_E_CARD;
    }
    n.size = size;
    n.check_sha = sha256 != NULL;
    if (sha256) memcpy(n.want, sha256, 32);
    n.fill = n.sec = n.nsec = 0;
    r = start_get(CVNET_JOB_FILE, url);
    if (r != CVNET_BUSY) file_drop();
    return r;
}
#endif

// ---- protocol 2 -------------------------------------------------------------------------
int cvnet_adapter_protocol(void) { return cvnet_adapter() ? n.protocol : 0; }

uint16_t cvnet_adapter_features(void) { return cvnet_adapter() ? n.features : 0; }

int cvnet_setup_start(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.features & CVNET_FEAT_NO_RADIO) return CVNET_E_NO_RADIO;
    if (!(n.features & CVNET_FEAT_SETUP)) return CVNET_E_OLD;
    return start(CVNET_JOB_SETUP, T_SETUP, NULL, 0, SETUP_MAX);
}

int cvnet_setup_stop(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (!(n.features & CVNET_FEAT_SETUP)) return CVNET_E_OLD;
    return start(CVNET_JOB_SETUP_STOP, T_SETUP_STOP, NULL, 0, FORGET_MAX);
}

bool cvnet_setup(cvnet_setup_t *s) {
    *s = n.setup;
    return cvnet_adapter() && n.setup.phase != CVNET_SETUP_OFF;
}

int cvnet_bootsel(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (!(n.features & CVNET_FEAT_BOOTSEL)) return CVNET_E_OLD;
    static const uint8_t magic[8] = {'B', 'O', 'O', 'T', 'S', 'E', 'L', '!'};
    return start(CVNET_JOB_BOOTSEL, T_BOOTSEL, magic, 8, FORGET_MAX);
}

void cvnet_cancel(void) {
    if (!n.tag) return;
    if (n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE) stop_fetch(CVNET_E_CANCELLED);
    else finish(CVNET_E_CANCELLED);
}

int cvnet_job(cvnet_job_t *j) {
    if (j) *j = n.job;
    return n.tag ? CVNET_BUSY : n.result;
}

// ---- words ---------------------------------------------------------------------------------
static const char *why_words(uint8_t why) {
    switch (why) {
    case CVNET_WHY_NOT_FOUND: return "That network isn't in range.";
    case CVNET_WHY_PASSWORD: return "The password is wrong.";
    case CVNET_WHY_NO_ADDRESS: return "The network gave no address.";
    case CVNET_WHY_TIMEOUT: return "Joining took too long.";
    case CVNET_WHY_LOST: return "The connection dropped.";
    case CVNET_WHY_CHIP: return "The adapter's Wi-Fi failed. Unplug it and plug it in again.";
    case CVNET_WHY_BAD_REQUEST: return "That name or password is too long.";
    default: return "It didn't work.";
    }
}

static const char *get_words(uint8_t why) {
    switch (why) {
    case CVNET_GET_NO_WIFI: return "The adapter isn't online.";
    case CVNET_GET_BAD_URL: return "The address is wrong.";
    case CVNET_GET_DNS: return "Couldn't find the server. Check the network.";
    case CVNET_GET_CONNECT: return "Couldn't reach the server.";
    case CVNET_GET_TLS: return "The secure connection failed.";
    case CVNET_GET_CERT: return "The server's certificate isn't right.";
    case CVNET_GET_HTTP: return "The server said no.";
    case CVNET_GET_REDIRECT: return "The server sent it somewhere else too many times.";
    case CVNET_GET_TIMEOUT: return "The server stopped answering.";
    case CVNET_GET_CUT: return "The download was cut off.";
    case CVNET_GET_HOST: return "The download stalled.";
    case CVNET_GET_CANCELLED: return "Stopped.";
    case CVNET_GET_MEMORY: return "The adapter ran out of memory.";
    default: return "The download failed.";
    }
}

const char *cvnet_words(int result, const cvnet_job_t *j) {
    switch (result) {
    case CVNET_OK: return "Done.";
    case CVNET_BUSY: return "Working...";
    case CVNET_E_NO_ADAPTER: return "No Wi-Fi adapter. Plug it into the USB hub.";
    case CVNET_E_LOST: return "The Wi-Fi adapter was unplugged.";
    case CVNET_E_TIMEOUT: return "The Wi-Fi adapter didn't answer.";
    case CVNET_E_BUSY: return "The Wi-Fi adapter is busy. Try again.";
    case CVNET_E_ARG: return "That's too long.";
    case CVNET_E_SIZE: return "The download was the wrong size.";
    case CVNET_E_SHA: return "The download didn't match. Nothing was changed.";
    case CVNET_E_CARD: return "Couldn't write to the card.";
    case CVNET_E_EXISTS: return "A file with that name is already there.";
    case CVNET_E_FULL: return "The card is full.";
    case CVNET_E_STOPPED: return "Stopped.";
    case CVNET_E_CANCELLED: return "Stopped.";
    case CVNET_E_TOO_BIG: return "The download was too big.";
    case CVNET_E_NO_RADIO: return "This Pico has no Wi-Fi. You need a Pico 2 W.";
    case CVNET_E_OLD: return "The Wi-Fi adapter needs an update for that.";
    case CVNET_E_ADAPTER:
        if (j && (j->kind == CVNET_JOB_GET || j->kind == CVNET_JOB_FILE)) return get_words(j->why);
        if (j && j->kind == CVNET_JOB_JOIN) return why_words(j->why);
        if (j && j->kind == CVNET_JOB_SETUP) return "The adapter's setup network didn't start.";
        return "The Wi-Fi adapter said no.";
    default: return "It didn't work.";
    }
}
