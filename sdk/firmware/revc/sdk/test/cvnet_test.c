// cvnet_test.c -- cvnet.c on the Mac (test/run.sh), against a small fake
// Parrot Wi-Fi adapter here that answers as PROTOCOL.md says: finding the
// adapter (HELLO, and a device that never answers), its status and events,
// a scan, joins that work and don't, a fetch whose body comes in pieces
// with the window and the ACKs kept to, a fetch that is cut, one that is
// too big, one the plugin stops, one with a 404, the adapter pulled out
// mid-fetch and plugged in again, frames with a bad CRC and garbage between
// frames, late replies to an old request, and an adapter that goes silent.
// Protocol 2: HELLO [2] to an old adapter (bad payload, then an empty HELLO)
// and to a new one (its features), setup's start, events and stop, no
// radio, and BOOTSEL with its magic.
// The card's side (cvnet_get_file) is tried in the kit's models, on card
// images, with the adapter's own model.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cvnet.h"
#include "cvnet_pvt.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// ---- the clock ------------------------------------------------------------------------------
static uint32_t clock_us;
uint32_t time_us_32(void) { return clock_us += 10; }

// ---- the fake adapter -----------------------------------------------------------------------
static uint32_t port = 0;               // cvnet_port_id()
static uint8_t to_cart[1 << 16];
static uint32_t tc_head, tc_tail;
static uint8_t from_cart[4096];
static uint32_t fc_len;
static bool answers = true;             // a device that is an adapter
static bool garbage;                    // bytes between frames, and a frame with a bad CRC, before each reply
static int proto = 1;                   // the fake's protocol: 1 is Parrot Wi-Fi 0.1.0
static uint16_t features = 0x0003;      // protocol 2's HELLO features
static int hellos_with_payload, hellos_empty;
static int setups, setup_stops, bootsels;
static uint8_t bootsel_magic[8];

// what the fake does with a GET
static const uint8_t *body;
static uint32_t body_len, body_sent, credit, cut_at = 0xFFFFFFFF;
static uint16_t http = 200;
static bool getting, give_length = true;
static uint8_t get_tag;
static uint32_t acks;                   // ACKs seen
static int get_count, cancels;

static uint16_t crc16(const uint8_t *p, uint32_t len) {
    uint16_t c = 0xFFFF;
    while (len--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

static void put(const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) to_cart[tc_head++ % sizeof to_cart] = p[i];
}

static void reply(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    if (garbage) {
        static const uint8_t junk[] = {'h', 'i', '\r', '\n', 0xA5, 0x82, 1, 0x05, 0x00, 1, 2, 3, 4, 5, 0x00, 0x00, 0xA5, 0x99, 0x99};
        put(junk, sizeof junk);
    }
    uint8_t h[5] = {0xA5, type, tag, (uint8_t)len, (uint8_t)(len >> 8)};
    uint8_t f[1100];
    memcpy(f, h, 5);
    memcpy(f + 5, p, len);
    const uint16_t c = crc16(f + 1, 4u + len);
    f[5 + len] = (uint8_t)c;
    f[6 + len] = (uint8_t)(c >> 8);
    put(f, 7u + len);
}

static uint8_t st_state = 2, st_why = 0, st_saved = 1;
static const char *st_ssid = "ParrotNet";

static uint16_t status_block(uint8_t *p) {
    p[0] = st_state, p[1] = st_why, p[2] = (uint8_t)(st_state == 2 ? -45 : 0), p[3] = st_saved;
    p[4] = 192, p[5] = 168, p[6] = 1, p[7] = 20;
    p[8] = (uint8_t)strlen(st_ssid);
    memcpy(p + 9, st_ssid, p[8]);
    return (uint16_t)(9 + p[8]);
}

static void end(uint8_t tag, uint8_t result) {
    uint8_t p[11] = {result, (uint8_t)http, (uint8_t)(http >> 8)};
    p[3] = (uint8_t)body_sent, p[4] = (uint8_t)(body_sent >> 8), p[5] = (uint8_t)(body_sent >> 16), p[6] = (uint8_t)(body_sent >> 24);
    reply(0x88, tag, p, 11);
    getting = false;
}

static void fake_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    uint8_t r[1024];
    switch (type) {
    case 1: {                                       // HELLO
        if (!answers) return;
        if (len) hellos_with_payload++;
        else hellos_empty++;
        if (proto == 1) {
            if (len) {                              // 0.1.0: bad payload
                r[0] = 2, r[1] = 1;
                return reply(0xFF, tag, r, 2);
            }
            const uint8_t h[] = {'P', 'W', 1, 0x00, 0x04, 5, '0', '.', '1', '.', '0', 4, 't', 'e', 's', 't'};
            return reply(0x81, tag, h, sizeof h);
        }
        const uint8_t pr = len ? (p[0] < 2 ? p[0] : 2) : 1;
        const uint8_t h[] = {'P', 'W', pr, 0x00, 0x04, 5, '0', '.', '2', '.', '0', 4, 't', 'e', 's', 't',
                             (uint8_t)features, (uint8_t)(features >> 8)};
        return reply(0x81, tag, h, sizeof h);
    }
    case 9: {                                       // SETUP
        if (proto == 1) { r[0] = 1, r[1] = type; return reply(0xFF, tag, r, 2); }
        setups++;
        if (features & 4) {
            r[0] = 1, r[1] = 0, r[2] = 0, r[3] = 0;
            return reply(0x89, tag, r, 4);
        }
        static const uint8_t ok[] = {0, 15, 'P', 'a', 'r', 'r', 'o', 't', 'C', 'a', 'r', 't', '-', 'A', 'B', '1', '2',
                                     8, 'k', 'q', '7', 'm', 'x', '2', 'p', 'a', 11, '1', '9', '2', '.', '1', '6', '8',
                                     '.', '4', '.', '1'};
        reply(0x89, tag, ok, sizeof ok);
        static const uint8_t ev[] = {1, 0, 0, 0};
        return reply(0xC3, 0, ev, sizeof ev);
    }
    case 10:                                        // SETUP_STOP
        setup_stops++;
        r[0] = 0;
        reply(0x8A, tag, r, 1);
        r[0] = 0, r[1] = 0, r[2] = 0, r[3] = 0;
        return reply(0xC3, 0, r, 4);
    case 11:                                        // BOOTSEL
        if (len != 8 || memcmp(p, "BOOTSEL!", 8)) { r[0] = 2, r[1] = type; return reply(0xFF, tag, r, 2); }
        bootsels++;
        memcpy(bootsel_magic, p, 8);
        r[0] = 0;
        return reply(0x8B, tag, r, 1);
    case 2:                                         // STATUS
        return reply(0x82, tag, r, status_block(r));
    case 3: {                                       // SCAN
        static const struct { int8_t rssi; uint8_t sec; const char *ssid; } nets[] = {
            {-40, 1, "ParrotNet"}, {-70, 0, "Cafe Free"}, {-82, 1, "Neighbour"}};
        uint16_t at = 1;
        r[0] = 3;
        for (int i = 0; i < 3; i++) {
            r[at++] = (uint8_t)nets[i].rssi, r[at++] = nets[i].sec, r[at++] = 6;
            r[at++] = (uint8_t)strlen(nets[i].ssid);
            memcpy(r + at, nets[i].ssid, strlen(nets[i].ssid));
            at += (uint16_t)strlen(nets[i].ssid);
        }
        return reply(0x83, tag, r, at);
    }
    case 4: {                                       // JOIN flags, ssid, password
        const char *ssid = (const char *)p + 2;
        const uint8_t ls = p[1], lp = p[2 + ls];
        const bool ok = ls == 9 && !memcmp(ssid, "ParrotNet", 9) && lp == 9 && !memcmp(p + 3 + ls, "parrot123", 9);
        st_state = ok ? 2 : 3;
        st_why = ok ? 0 : (ls == 9 && !memcmp(ssid, "ParrotNet", 9) ? 2 : 1);
        r[0] = st_why;
        return reply(0x84, tag, r, (uint16_t)(1 + status_block(r + 1)));
    }
    case 5:                                         // FORGET
        st_state = 0, st_saved = 0;
        r[0] = 0;
        return reply(0x85, tag, r, 1);
    case 6: {                                       // GET window, url
        get_count++;
        if (getting) {
            r[0] = 3, r[1] = 6;
            return reply(0xFF, tag, r, 2);
        }
        credit = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        getting = true;
        get_tag = tag;
        body_sent = 0;
        const uint32_t l = give_length ? body_len : 0xFFFFFFFF;
        uint8_t h[7] = {(uint8_t)http, (uint8_t)(http >> 8), (uint8_t)l, (uint8_t)(l >> 8), (uint8_t)(l >> 16), (uint8_t)(l >> 24), 0};
        reply(0x86, tag, h, 7);
        if (http != 200) end(tag, 7);
        return;
    }
    case 7: {                                       // ACK
        const uint32_t a = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        credit += a;
        acks++;
        return;
    }
    case 8:                                         // CANCEL
        cancels++;
        if (getting) end(get_tag, 12);
        return;
    }
    (void)len;
}

// the fake's turn: frames the cart sent, then the body as the credit allows
static void fake_task(void) {
    uint32_t at = 0;
    while (fc_len - at >= 7) {
        if (from_cart[at] != 0xA5) { at++; continue; }
        const uint16_t len = (uint16_t)(from_cart[at + 3] | from_cart[at + 4] << 8);
        if (fc_len - at < 7u + len) break;
        const uint16_t c = (uint16_t)(from_cart[at + 5 + len] | from_cart[at + 6 + len] << 8);
        if (c == crc16(from_cart + at + 1, 4u + len)) fake_request(from_cart[at + 1], from_cart[at + 2], from_cart + at + 5, len);
        at += 7u + len;
    }
    memmove(from_cart, from_cart + at, fc_len - at);
    fc_len -= at;
    while (getting && credit && body_sent < body_len) {
        if (body_sent >= cut_at) { end(get_tag, 10); return; }
        uint32_t m = body_len - body_sent;
        if (m > 1024) m = 1024;
        if (m > credit) m = credit;
        if (body_sent + m > cut_at) m = cut_at - body_sent;
        reply(0x87, get_tag, body + body_sent, (uint16_t)m);
        body_sent += m;
        credit -= m;                            // (credit: the window less what's out unacknowledged)
    }
    if (getting && body_sent == body_len) end(get_tag, 0);
}

// cvnet_pvt.h, as the cart's cvusb_net.c gives it
uint32_t cvnet_port_id(void) { return port; }
int cvnet_port_read(uint8_t *buf, int max, bool waiting) {
    (void)waiting;
    int n = 0;
    while (n < max && tc_tail != tc_head) buf[n++] = to_cart[tc_tail++ % sizeof to_cart];
    return n;
}
uint32_t cvnet_port_room(void) { return port ? (uint32_t)(sizeof from_cart - fc_len) : 0; }
bool cvnet_port_write(const uint8_t *buf, uint32_t n) {
    if (!port || fc_len + n > sizeof from_cart) return false;
    memcpy(from_cart + fc_len, buf, n);
    fc_len += n;
    return true;
}

// ---- driving it -----------------------------------------------------------------------------
static void plug(bool in) {
    static uint32_t id;
    port = in ? ++id : 0;
    tc_head = tc_tail = 0;
    fc_len = 0;
    getting = false;
}

static void run(int passes) {
    for (int i = 0; i < passes; i++) {
        cvnet_poll();
        fake_task();
        clock_us += 1000;
    }
}

// until the request ends (or passes run out): its result
static int wait_job(int passes, cvnet_job_t *j) {
    for (int i = 0; i < passes; i++) {
        const int r = cvnet_job(j);
        if (r != CVNET_BUSY) return r;
        run(1);
    }
    return cvnet_job(j);
}

// a body: the plugin's sink
static uint8_t got[200000];
static uint32_t got_n, stop_after = 0xFFFFFFFF;
static bool sink(void *ctx, const uint8_t *d, uint32_t n) {
    (void)ctx;
    if (got_n + n > sizeof got) return false;
    memcpy(got + got_n, d, n);
    got_n += n;
    return got_n < stop_after;
}

static uint8_t big[150000];

static void test_find(void) {
    cvnet_wifi_t w;
    CHECK(!cvnet_adapter() && !cvnet_wifi(&w));
    CHECK(cvnet_scan() == CVNET_E_NO_ADAPTER);
    answers = false;                        // a serial device that isn't one
    plug(true);
    run(200);
    CHECK(!cvnet_adapter());
    run(20000);                             // it stops asking
    CHECK(!cvnet_adapter());
    answers = true;
    plug(false);
    run(5);
    plug(true);                             // a real one
    run(50);
    CHECK(cvnet_adapter());
    CHECK(!strcmp(cvnet_adapter_version(), "0.1.0"));
    run(4000);                              // its status, asked for
    CHECK(cvnet_wifi(&w) && w.state == CVNET_WIFI_ONLINE && !strcmp(w.ssid, "ParrotNet") && w.rssi == -45 && w.saved);
    CHECK(w.ip[0] == 192 && w.ip[3] == 20);
}

static void test_events(void) {
    uint8_t r[64];
    st_state = 3, st_why = 5;               // it lost the network: an event
    reply(0xC2, 0, r, status_block(r));
    run(2);
    cvnet_wifi_t w;
    CHECK(cvnet_wifi(&w) && w.state == CVNET_WIFI_OFFLINE && w.why == CVNET_WHY_LOST);
    st_state = 2, st_why = 0;
    reply(0xC2, 0, r, status_block(r));
    run(2);
    CHECK(cvnet_wifi(&w) && w.state == CVNET_WIFI_ONLINE);
}

static void test_scan_join(void) {
    cvnet_job_t j;
    CHECK(cvnet_scan() == CVNET_BUSY);
    CHECK(cvnet_scan() == CVNET_E_BUSY);    // one at a time
    CHECK(wait_job(100, &j) == CVNET_OK);
    cvnet_net_t nets[8];
    const int k = cvnet_scan_list(nets, 8);
    CHECK(k == 3 && !strcmp(nets[0].ssid, "ParrotNet") && nets[0].rssi == -40 && nets[0].secure);
    CHECK(!strcmp(nets[1].ssid, "Cafe Free") && !nets[1].secure);
    CHECK(cvnet_scan_list(nets, 1) == 1);

    CHECK(cvnet_join("ParrotNet", "wrong", true) == CVNET_BUSY);
    CHECK(wait_job(100, &j) == CVNET_E_ADAPTER && j.why == CVNET_WHY_PASSWORD);
    CHECK(!strcmp(cvnet_words(CVNET_E_ADAPTER, &j), "The password is wrong."));
    cvnet_wifi_t w;
    CHECK(cvnet_wifi(&w) && w.state == CVNET_WIFI_OFFLINE);
    CHECK(cvnet_join("Nowhere", "x", true) == CVNET_BUSY);
    CHECK(wait_job(100, &j) == CVNET_E_ADAPTER && j.why == CVNET_WHY_NOT_FOUND);
    CHECK(cvnet_join("ParrotNet", "parrot123", true) == CVNET_BUSY);
    CHECK(wait_job(100, &j) == CVNET_OK);
    CHECK(cvnet_wifi(&w) && w.state == CVNET_WIFI_ONLINE);
    CHECK(cvnet_join("", "x", true) == CVNET_E_ARG);
    CHECK(cvnet_join("123456789012345678901234567890123", "x", true) == CVNET_E_ARG);
    CHECK(cvnet_forget() == CVNET_BUSY);
    CHECK(wait_job(100, &j) == CVNET_OK);
    CHECK(cvnet_wifi(&w) && w.state == CVNET_WIFI_NONE && !w.saved);
    st_state = 2, st_saved = 1;
}

static void get_case(uint32_t len, uint32_t max, int want, const char *what) {
    cvnet_job_t j;
    got_n = 0;
    body_len = len;
    const uint32_t a0 = acks;
    const int r = cvnet_get("https://plasticbugs.github.io/parrot-cart-plugins/registry.json", sink, NULL, max);
    CHECK(r == CVNET_BUSY);
    const int e = wait_job(5000, &j);
    if (e != want) printf("  %s: %d, wanted %d\n", what, e, want);
    CHECK(e == want);
    if (want == CVNET_OK) {
        CHECK(got_n == len && !memcmp(got, body, len) && j.got == len);
        CHECK(j.http == 200 && (j.length == len || !give_length));
        CHECK(len <= 4096 || acks > a0);     // past the window: it was opened again as the body went
    }
    run(5);
}

// the last fetch's SHA-256 is hex?
static bool sha_is(const char *hex) {
    cvnet_job_t j;
    cvnet_job(&j);
    char h[65];
    for (int i = 0; i < 32; i++) snprintf(h + 2 * i, 3, "%02x", j.sha256[i]);
    return !strcmp(h, hex);
}

static void test_get(void) {
    static const uint8_t abc[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    body = abc;
    get_case(3, 1000, CVNET_OK, "abc");
    CHECK(sha_is("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    get_case(56, 1000, CVNET_OK, "56 bytes");
    CHECK(sha_is("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    for (uint32_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 7 + (i >> 9));
    body = big;
    get_case(0, 1000, CVNET_OK, "empty");
    CHECK(sha_is("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    get_case(1, 1000, CVNET_OK, "one byte");
    get_case(1024, 2000, CVNET_OK, "one frame");
    get_case(4096, 5000, CVNET_OK, "the window");
    get_case(150000, 200000, CVNET_OK, "150 KB");
    CHECK(sha_is("a14c1a9b4d1297636498ba2d0091e298a3d7e7890257fe2b1c036541565a7727"));
    give_length = false;
    get_case(9999, 200000, CVNET_OK, "no length");
    CHECK(sha_is("d759c651d743b95ae85d14ada372d4261502b119c2605d44a060e08badf651fd"));
    get_case(9999, 5000, CVNET_E_TOO_BIG, "no length, too big");
    give_length = true;
    get_case(9999, 5000, CVNET_E_TOO_BIG, "too big at HEAD");
    const int c0 = cancels;
    stop_after = 3000;
    get_case(50000, 200000, CVNET_E_STOPPED, "stopped by the plugin");
    stop_after = 0xFFFFFFFF;
    CHECK(cancels == c0 + 1);
    cut_at = 20000;
    get_case(50000, 200000, CVNET_E_ADAPTER, "cut");
    cvnet_job_t j;
    cvnet_job(&j);
    CHECK(j.why == CVNET_GET_CUT && !strcmp(cvnet_words(CVNET_E_ADAPTER, &j), "The download was cut off."));
    cut_at = 0xFFFFFFFF;
    http = 404;
    get_case(100, 1000, CVNET_E_ADAPTER, "404");
    cvnet_job(&j);
    CHECK(j.why == CVNET_GET_HTTP && j.http == 404);
    http = 200;
    garbage = true;                          // junk and a bad frame before each reply
    get_case(9999, 200000, CVNET_OK, "with garbage");
    CHECK(sha_is("d759c651d743b95ae85d14ada372d4261502b119c2605d44a060e08badf651fd"));
    garbage = false;
    CHECK(cvnet_get("", sink, NULL, 10) == CVNET_E_ARG);
}

static void test_unplug(void) {
    cvnet_job_t j;
    body_len = 100000;
    got_n = 0;
    CHECK(cvnet_get("https://x/y", sink, NULL, 200000) == CVNET_BUSY);
    run(10);
    plug(false);                             // pulled out mid-fetch
    CHECK(wait_job(10, &j) == CVNET_E_LOST);
    CHECK(!cvnet_adapter());
    CHECK(cvnet_get("https://x/y", sink, NULL, 200000) == CVNET_E_NO_ADAPTER);
    plug(true);
    run(50);
    CHECK(cvnet_adapter());
    get_case(5000, 200000, CVNET_OK, "after a replug");
}

static void test_cancel_and_late(void) {
    cvnet_job_t j;
    body_len = 100000;
    got_n = 0;
    CHECK(cvnet_get("https://x/y", sink, NULL, 200000) == CVNET_BUSY);
    run(3);
    cvnet_cancel();
    CHECK(cvnet_job(&j) == CVNET_E_CANCELLED);
    run(20);                                  // the old fetch's late frames: ignored
    CHECK(cvnet_job(&j) == CVNET_E_CANCELLED);
    get_case(3000, 200000, CVNET_OK, "after a cancel");
}

static void test_silent(void) {
    // the adapter stops answering (hung): the fetch times out, and it is asked who it is again
    cvnet_job_t j;
    body_len = 100000;
    CHECK(cvnet_get("https://x/y", sink, NULL, 200000) == CVNET_BUSY);
    run(2);
    // nothing more in either direction
    for (int i = 0; i < 60000 && cvnet_job(&j) == CVNET_BUSY; i++) {
        cvnet_poll();
        fc_len = 0;
        tc_tail = tc_head;
        clock_us += 1000;
    }
    CHECK(cvnet_job(&j) == CVNET_E_TIMEOUT);
    answers = true;
}

static void test_protocol2(void) {
    // the old adapter above: HELLO [2] first, then an empty one
    CHECK(hellos_with_payload >= 1 && hellos_empty >= 1);
    CHECK(cvnet_adapter_protocol() == 0 || cvnet_adapter_protocol() == 1);
    plug(false);
    run(5);
    proto = 1;
    plug(true);
    run(50);
    CHECK(cvnet_adapter() && cvnet_adapter_protocol() == 1 && cvnet_adapter_features() == 0);
    cvnet_link_t l;
    cvnet_link(&l);                           // the diagnostic page's view: answered, after the fallback
    CHECK(l.port && l.state == 2 && l.hello_v1 && l.hello_tries >= 2);
    CHECK(cvnet_setup_start() == CVNET_E_OLD && cvnet_bootsel() == CVNET_E_OLD);
    CHECK(setups == 0 && bootsels == 0);

    plug(false);
    run(5);
    cvnet_link(&l);
    CHECK(!l.port && l.state == 0 && l.mounts >= 2 && l.umounts == l.mounts);
    plug(true);
    run(50);

    // a new one
    proto = 2;
    hellos_with_payload = hellos_empty = 0;
    plug(false);
    run(5);
    plug(true);
    run(50);
    CHECK(cvnet_adapter() && cvnet_adapter_protocol() == 2 && cvnet_adapter_features() == 3);
    CHECK(!strcmp(cvnet_adapter_version(), "0.2.0") && hellos_empty == 0);
    cvnet_setup_t su;
    CHECK(!cvnet_setup(&su) && su.phase == CVNET_SETUP_OFF);
    cvnet_job_t j;
    CHECK(cvnet_setup_start() == CVNET_BUSY);
    CHECK(wait_job(100, &j) == CVNET_OK && j.kind == CVNET_JOB_SETUP);
    run(2);
    CHECK(cvnet_setup(&su) && su.phase == CVNET_SETUP_WAITING && !strcmp(su.network, "ParrotCart-AB12") &&
          !strcmp(su.password, "kq7mx2pa") && !strcmp(su.page, "192.168.4.1"));
    // the phone, the page, the join
    static const uint8_t ev1[] = {3, 0, 1, 0};
    reply(0xC3, 0, ev1, sizeof ev1);
    run(2);
    CHECK(cvnet_setup(&su) && su.phase == CVNET_SETUP_PAGE && su.phones == 1);
    static const uint8_t ev2[] = {6, 2, 1, 9, 'P', 'a', 'r', 'r', 'o', 't', 'N', 'e', 't'};
    reply(0xC3, 0, ev2, sizeof ev2);
    run(2);
    CHECK(cvnet_setup(&su) && su.phase == CVNET_SETUP_FAILED && su.why == CVNET_WHY_PASSWORD && !strcmp(su.ssid, "ParrotNet"));
    static const uint8_t ev3[] = {5, 0, 1, 9, 'P', 'a', 'r', 'r', 'o', 't', 'N', 'e', 't'};
    reply(0xC3, 0, ev3, sizeof ev3);
    run(2);
    CHECK(cvnet_setup(&su) && su.phase == CVNET_SETUP_ONLINE);
    static const uint8_t ev4[] = {0, 0, 0, 0};
    reply(0xC3, 0, ev4, sizeof ev4);
    run(2);
    CHECK(!cvnet_setup(&su) && su.phase == CVNET_SETUP_OFF && !strcmp(su.ssid, "ParrotNet") && !su.password[0]);
    // started again, and stopped
    CHECK(cvnet_setup_start() == CVNET_BUSY && wait_job(100, &j) == CVNET_OK);
    CHECK(cvnet_setup_stop() == CVNET_BUSY && wait_job(100, &j) == CVNET_OK && setup_stops == 1);
    run(2);
    CHECK(!cvnet_setup(&su) && su.phase == CVNET_SETUP_OFF);
    // BOOTSEL: the magic, and then the adapter goes
    CHECK(cvnet_bootsel() == CVNET_BUSY && wait_job(100, &j) == CVNET_OK && j.kind == CVNET_JOB_BOOTSEL);
    CHECK(bootsels == 1 && !memcmp(bootsel_magic, "BOOTSEL!", 8));
    plug(false);
    run(5);
    CHECK(!cvnet_adapter() && cvnet_adapter_features() == 0 && cvnet_adapter_protocol() == 0);
    CHECK(cvnet_bootsel() == CVNET_E_NO_ADAPTER);

    // a Pico 2 with no radio
    features = 0x0007;
    plug(true);
    run(50);
    CHECK(cvnet_adapter() && (cvnet_adapter_features() & CVNET_FEAT_NO_RADIO));
    CHECK(cvnet_setup_start() == CVNET_E_NO_RADIO);
    CHECK(!strcmp(cvnet_words(CVNET_E_NO_RADIO, NULL), "This Pico has no Wi-Fi. You need a Pico 2 W."));
    features = 0x0003;
    // and the old protocol for the rest
    proto = 1;
    plug(false);
    run(5);
    plug(true);
    run(50);
}

int main(void) {
    test_find();
    test_events();
    test_scan_join();
    test_get();
    test_unplug();
    test_cancel_and_late();
    test_silent();
    test_protocol2();
    printf("cvnet_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
