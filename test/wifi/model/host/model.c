/* parrotwifi-model: the Parrot Wi-Fi adapter on a Mac (or any POSIX box),
 * running the same core as the Pico, with fake Wi-Fi and real TCP.
 * See host/build.sh and README.md. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/un.h>

#include "../core/pw.h"
#include "../core/pw_plat.h"
#include "../core/pw_tls.h"
#include "../core/pw_creds.h"

static const char USAGE[] =
    "parrotwifi-model: the Parrot Wi-Fi adapter, modelled on this computer\n"
    "\n"
    "  --socket PATH        listen on a Unix socket, one client at a time; each\n"
    "                       client is a freshly plugged-in adapter\n"
    "  --stdio              speak on stdin/stdout instead (one session)\n"
    "  --network SSID:PASSWORD[:RSSI]   a fake network (repeatable; empty\n"
    "                       password = open). Default: ParrotNet:parrot123:-45,\n"
    "                       \"Cafe Free::-70\", Neighbour:secret99:-82\n"
    "  --join-ms N          how long a join takes (default 1500)\n"
    "  --creds FILE         where the saved network is kept (default: memory)\n"
    "  --online SSID        start with SSID (a --network) saved, and join it at\n"
    "                       once: online a moment after each plug-in\n"
    "  --map FROM=TO        fetch URLs that start with FROM from TO instead\n"
    "  --allow HOST         a host it may connect to (127.0.0.1 and localhost\n"
    "                       always may; nothing else unless allowed)\n"
    "  --ca FILE            an extra root certificate (PEM)\n"
    "  --cut-after N        drop the client (once) when N body bytes have gone\n"
    "                       into DATA frames; what is still buffered is lost,\n"
    "                       as with a pulled cable\n"
    "  --rate BPS           at most this many bytes a second from servers (TCP,\n"
    "                       and UDP: TNFS and the FujiNet units)\n"
    "  --latency-ms N       each UDP datagram from a server waits N ms more\n"
    "  --loss-pct N         each UDP datagram, in or out, is lost N times in 100\n"
    "                       (the same ones every run)\n"
    "  --power-save-ms N    while the radio's power save is on (the default),\n"
    "                       each UDP datagram in waits up to N ms more, as the\n"
    "                       Pico's radio dozes between beacons. POWER_SAVE off\n"
    "                       (0.2.2) ends the wait\n"
    "  --log FILE           a line per frame, connect, redirect and result\n"
    "  --setup-port N       setup mode's web page on 127.0.0.1:N (the phone's\n"
    "                       side; the first visit counts as a phone joining)\n"
    "  --send-port N        Transmit Files' page on 127.0.0.1:N, while it is on\n"
    "                       (without it, SEND START fails)\n"
    "  --mdns-port N        multicast DNS with a pretend network on 127.0.0.1:N\n"
    "                       (tests/ippserv.py), for printing\n"
    "  --send-shown HOST    what the page's address is said to be (it still listens\n"
    "                       on 127.0.0.1): a browser must ask for that Host\n"
    "  --send-rate BPS      at most this many bytes a second from browsers\n"
    "  --send-latency-ms N  each read from a browser waits N ms (a slow phone)\n"
    "  --send-drop N        cut a browser's connection after each N bytes from it\n"
    "  --no-radio           a Pico 2 with no Wi-Fi chip\n"
    "  --fw-version X       HELLO says this version (default " PW_FW_VERSION ")\n"
    "  --protocol1          answer as Parrot Wi-Fi 0.1.0 did: protocol 1 only\n"
    "  --act-as VERSION     answer as an older firmware did: 0.1.0 (protocol 1\n"
    "                       only), 0.2.0 (setup and BOOTSEL, no FujiNet or TNFS),\n"
    "                       0.2.1 (and FujiNet and TNFS, without 0.2.2's TNFS\n"
    "                       folders, Wi-Fi details and power save), 0.2.2 or\n"
    "                       0.2.3 (the same features, without 0.2.4's JSON)\n"
    "                       or 0.2.4 (without 0.3.0's page for Transmit Files) or\n"
    "                       0.3.0 or 0.4.0 (without 0.5.0's printing)\n"
    "  --bootsel-log FILE   BOOTSEL appends a line here, then the session ends\n"
    "                       (the adapter left for its USB bootloader)\n";

/* ---------------- options ---------------- */

typedef struct {
    uint8_t ssid[32];
    int ssid_len;
    uint8_t pw[64];
    int pw_len;
    int rssi;
} fake_net_t;

static fake_net_t g_nets[32];
static int g_nnets;
static const char *g_creds_file;
static struct { char *from, *to; } g_maps[32];
static int g_nmaps;
static const char *g_allow[64] = { "127.0.0.1", "localhost" };
static int g_nallow = 2;
static uint64_t g_cut_after;
static int g_cut_done;
static uint64_t g_rate;
static FILE *g_log;
static uint32_t g_join_ms = 1500;
static int g_online = -1;               /* --online: that network's place in g_nets */
static uint32_t g_latency_ms, g_ps_ms, g_loss_pct;
static int g_setup_port;
static int g_send_port;
static const char *g_send_shown;
static uint64_t g_send_rate, g_send_drop;
static uint32_t g_send_latency;
static int g_no_radio;
static const char *g_bootsel_log;
static int g_bootsel_now;

static void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "parrotwifi-model: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(2);
}

static void add_network(const char *spec)
{
    if (g_nnets >= (int)(sizeof g_nets / sizeof g_nets[0]))
        die("too many networks");
    const char *c1 = strchr(spec, ':');
    if (!c1)
        die("--network wants SSID:PASSWORD[:RSSI], not %s", spec);
    fake_net_t *n = &g_nets[g_nnets++];
    memset(n, 0, sizeof *n);
    size_t sl = (size_t)(c1 - spec);
    if (sl == 0 || sl > 32)
        die("--network: the SSID must be 1 to 32 bytes");
    memcpy(n->ssid, spec, sl);
    n->ssid_len = (int)sl;
    const char *rest = c1 + 1;
    size_t rl = strlen(rest);
    n->rssi = -50;
    const char *c2 = strrchr(rest, ':');
    if (c2) {
        char *end;
        long v = strtol(c2 + 1, &end, 10);
        if (*end == 0 && end != c2 + 1 && v <= 0 && v >= -127) {
            n->rssi = (int)v;
            rl = (size_t)(c2 - rest);
        }
    }
    if (rl > 63)
        die("--network: the password must be at most 63 bytes");
    memcpy(n->pw, rest, rl);
    n->pw_len = (int)rl;
}

/* ---------------- time and logging ---------------- */

uint32_t plat_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static uint32_t g_t0;

static void logline(const char *fmt, ...)
{
    if (!g_log)
        return;
    va_list ap;
    va_start(ap, fmt);
    uint32_t t = plat_ms() - g_t0;
    fprintf(g_log, "%6u.%03u ", t / 1000, t % 1000);
    vfprintf(g_log, fmt, ap);
    fputc('\n', g_log);
    fflush(g_log);
    va_end(ap);
}

void plat_log(const char *line)
{
    logline("%s", line);
}

static const char *type_name(uint8_t t)
{
    switch (t) {
    case 0x01: return "HELLO";
    case 0x02: return "STATUS";
    case 0x03: return "SCAN";
    case 0x04: return "JOIN";
    case 0x05: return "FORGET";
    case 0x06: return "GET";
    case 0x07: return "ACK";
    case 0x08: return "CANCEL";
    case 0x81: return "HELLO";
    case 0x82: return "STATUS";
    case 0x83: return "SCAN";
    case 0x84: return "JOIN";
    case 0x85: return "FORGET";
    case 0x86: return "HEAD";
    case 0x87: return "DATA";
    case 0x88: return "END";
    case 0xC2: return "EVENT";
    case 0x10: return "FUJI";
    case 0x11: return "FRESET";
    case 0x12: return "TNFSGET";
    case 0x13: return "TNFSSTAT";
    case 0x90: return "FUJI";
    case 0x91: return "FRESET";
    case 0x93: return "TNFSSTAT";
    case 0xC8: return "FUJIEV";
    case 0x20: return "SSTART";
    case 0x21: return "SSTOP";
    case 0x22: return "SINFO";
    case 0x23: return "SANSW";
    case 0x24: return "SACK";
    case 0xA0: return "SSTART";
    case 0xA1: return "SSTOP";
    case 0xA2: return "SINFO";
    case 0xD0: return "SENDEV";
    case 0xD1: return "ASK";
    case 0xD2: return "PART";
    case 0xD3: return "PDATA";
    case 0xD4: return "PEND";
    case 0xFF: return "ERROR";
    default: return "?";
    }
}

void plat_log_frame(int out, uint8_t type, uint8_t tag, uint16_t len)
{
    logline("%s %02X %-6s tag %3u len %4u", out ? "out" : "in ", type, type_name(type), tag, len);
}

static int g_led = -1;

void plat_led(int on)
{
    g_led = on;
}

/* ---------------- USB: the client connection ---------------- */

static int g_cin = -1, g_cout = -1;
static uint8_t g_in[65536];
static size_t g_in_off, g_in_len;
static uint8_t g_out[4096];         /* like the Pico's CDC TX FIFO */
static size_t g_out_len;

int plat_usb_read(uint8_t *buf, int max)
{
    size_t n = g_in_len - g_in_off;
    if (n > (size_t)max)
        n = (size_t)max;
    memcpy(buf, g_in + g_in_off, n);
    g_in_off += n;
    return (int)n;
}

int plat_usb_room(void)
{
    return (int)(sizeof g_out - g_out_len);
}

int plat_usb_write(const uint8_t *buf, int len)
{
    size_t n = sizeof g_out - g_out_len;
    if ((size_t)len < n)
        n = (size_t)len;
    memcpy(g_out + g_out_len, buf, n);
    g_out_len += n;
    return (int)n;
}

/* ---------------- fake Wi-Fi ---------------- */

static struct {
    int status;                 /* PLAT_WIFI_* */
    int pending;                /* the result when the join ends */
    uint32_t t0, join_ms;
    int net;
    int scanning;
    uint32_t scan_t0;
} g_wifi;

static const uint8_t g_ip[4] = { 192, 168, 4, 20 };

int plat_wifi_join(const uint8_t *ssid, int ssid_len, const uint8_t *pw, int pw_len)
{
    if (g_no_radio)
        return -1;
    g_wifi.net = -1;
    g_wifi.pending = PLAT_WIFI_NONET;
    for (int i = 0; i < g_nnets; i++) {
        fake_net_t *n = &g_nets[i];
        if (n->ssid_len == ssid_len && memcmp(n->ssid, ssid, (size_t)ssid_len) == 0) {
            g_wifi.net = i;
            if (n->pw_len == pw_len && memcmp(n->pw, pw, (size_t)pw_len) == 0)
                g_wifi.pending = PLAT_WIFI_UP;
            else
                g_wifi.pending = PLAT_WIFI_BADAUTH;
            break;
        }
    }
    g_wifi.status = PLAT_WIFI_JOINING;
    g_wifi.t0 = plat_ms();
    g_wifi.join_ms = g_wifi.net >= 0 && g_wifi.net == g_online ? 0 : g_join_ms;    /* --online: at once */
    logline("wifi: joining a %d byte name, takes %u ms", ssid_len, g_wifi.join_ms);
    return 0;
}

int plat_wifi_status(uint8_t ip[4])
{
    if (g_wifi.status == PLAT_WIFI_JOINING && (uint32_t)(plat_ms() - g_wifi.t0) >= g_wifi.join_ms)
        g_wifi.status = g_wifi.pending;
    if (g_wifi.status == PLAT_WIFI_UP)
        memcpy(ip, g_ip, 4);
    return g_wifi.status;
}

void plat_wifi_leave(void)
{
    g_wifi.status = PLAT_WIFI_DOWN;
}

int plat_wifi_rssi(void)
{
    return (g_wifi.status == PLAT_WIFI_UP && g_wifi.net >= 0) ? g_nets[g_wifi.net].rssi : 0;
}

/* pretend details: the 192.168.4.x network, a locally administered MAC,
 * a BSSID from the network's place in the list */
void plat_wifi_info(plat_wifi_info_t *i, int online)
{
    static const uint8_t mac[6] = { 0x02, 0x50, 0x57, 0x00, 0x00, 0x01 };
    memset(i, 0, sizeof *i);
    if (g_no_radio)
        return;
    memcpy(i->mac, mac, 6);
    if (!online)
        return;
    static const uint8_t mask[4] = { 255, 255, 255, 0 }, gw[4] = { 192, 168, 4, 1 };
    memcpy(i->netmask, mask, 4);
    memcpy(i->gateway, gw, 4);
    memcpy(i->dns, gw, 4);
    i->bssid[0] = 0x02;
    i->bssid[5] = (uint8_t)(g_wifi.net + 1);
}

static int g_power_save = 1;

int plat_wifi_power_save(int on)
{
    if (g_no_radio)
        return -1;
    if (g_power_save != (on != 0))
        logline("wifi: power save %s", on ? "on (the Pico's PM2)" : "off (CYW43_NONE_PM)");
    g_power_save = on != 0;
    return 0;
}

int plat_wifi_scan_start(void)
{
    if (g_no_radio)
        return -1;
    g_wifi.scanning = 1;
    g_wifi.scan_t0 = plat_ms();
    return 0;
}

int plat_wifi_scan_busy(void)
{
    if (g_wifi.scanning && (uint32_t)(plat_ms() - g_wifi.scan_t0) >= 2000) {
        for (int i = 0; i < g_nnets; i++)
            pw_scan_result(g_nets[i].ssid, g_nets[i].ssid_len, g_nets[i].rssi,
                           1 + (i * 5) % 11, g_nets[i].pw_len > 0);
        g_wifi.scanning = 0;
    }
    return g_wifi.scanning;
}

/* ---------------- the saved network ---------------- */

static uint8_t g_mem_rec[PW_CREDS_REC];

int plat_creds_load(uint8_t *rec, int len)
{
    memset(rec, 0xFF, (size_t)len);
    if (!g_creds_file) {
        memcpy(rec, g_mem_rec, (size_t)len);
        return 0;
    }
    FILE *f = fopen(g_creds_file, "rb");
    if (!f)
        return 0;               /* nothing saved yet */
    size_t n = fread(rec, 1, (size_t)len, f);
    (void)n;
    fclose(f);
    return 0;
}

int plat_creds_save(const uint8_t *rec, int len)
{
    if (!g_creds_file) {
        memcpy(g_mem_rec, rec, (size_t)len);
        return 0;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.new", g_creds_file);
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return -1;
    int ok = fwrite(rec, 1, (size_t)len, f) == (size_t)len;
    ok &= fclose(f) == 0;
    if (!ok || rename(tmp, g_creds_file) != 0)
        return -1;
    logline("creds: saved to the creds file");
    return 0;
}

int plat_creds_erase(void)
{
    if (!g_creds_file) {
        memset(g_mem_rec, 0xFF, sizeof g_mem_rec);
        return 0;
    }
    if (unlink(g_creds_file) != 0 && errno != ENOENT)
        return -1;
    logline("creds: erased");
    return 0;
}

/* ---------------- TCP ---------------- */

/* PLAT_TCP_MAX connections at once, as on the Pico; an id is its slot */
typedef struct {
    int fd;                     /* -1: the slot is free */
    int state;
    int32_t detail;
    double tokens;              /* --rate */
    uint32_t tokens_t;
} model_conn_t;
static model_conn_t g_conns[PLAT_TCP_MAX];

static void conns_init(void)
{
    static int done;
    if (done)
        return;
    done = 1;
    for (int i = 0; i < PLAT_TCP_MAX; i++)
        g_conns[i].fd = -1;
}

static model_conn_t *conn_of(int id)
{
    return (id >= 0 && id < PLAT_TCP_MAX) ? &g_conns[id] : NULL;
}

static int allowed(const char *host)
{
    for (int i = 0; i < g_nallow; i++)
        if (strcasecmp(g_allow[i], host) == 0)     /* host names ignore case */
            return 1;
    return 0;
}

static void set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

/* a slot for a new connection: free ones have fd -1 and state FAILED, so
 * one that failed at once (fd -1) still answers state until closed; used
 * marks the ones handed out */
static uint8_t g_conn_used[PLAT_TCP_MAX];

int plat_tcp_open(const char *host, uint16_t port)
{
    conns_init();
    int id = -1;
    for (int i = 0; i < PLAT_TCP_MAX; i++)
        if (!g_conn_used[i]) {
            id = i;
            break;
        }
    if (id < 0) {
        logline("connect %s:%u: no connection free", host, port);
        return -1;
    }
    model_conn_t *c = &g_conns[id];
    g_conn_used[id] = 1;
    c->fd = -1;
    c->detail = 0;
    c->tokens = 0;
    c->tokens_t = plat_ms();
    if (!allowed(host)) {
        logline("connect %s:%u: not allowed (use --allow)", host, port);
        c->state = PLAT_TCP_FAILED;
        return id;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;          /* the Pico is IPv4 only */
    hints.ai_socktype = SOCK_STREAM;
    char ps[8];
    snprintf(ps, sizeof ps, "%u", port);
    int e = getaddrinfo(host, ps, &hints, &res);
    if (e || !res) {
        logline("dns %s: %s", host, gai_strerror(e));
        c->state = PLAT_TCP_DNS_FAILED;
        c->detail = e;
        return id;
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        freeaddrinfo(res);
        c->state = PLAT_TCP_FAILED;
        c->detail = errno;
        return id;
    }
    set_nonblock(fd);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    int r = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    c->fd = fd;
    if (r == 0) {
        c->state = PLAT_TCP_OPEN;
    } else if (errno == EINPROGRESS) {
        c->state = PLAT_TCP_CONNECTING;
    } else {
        c->state = PLAT_TCP_FAILED;
        c->detail = errno;
    }
    return id;
}

int plat_tcp_state(int id, int32_t *detail)
{
    model_conn_t *c = conn_of(id);
    if (!c || !g_conn_used[id]) {
        if (detail)
            *detail = 0;
        return PLAT_TCP_FAILED;
    }
    if (c->state == PLAT_TCP_CONNECTING) {
        struct pollfd p = { c->fd, POLLOUT, 0 };
        if (poll(&p, 1, 0) > 0) {
            int err = 0;
            socklen_t l = sizeof err;
            getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &err, &l);
            if (err) {
                c->state = PLAT_TCP_FAILED;
                c->detail = err;
                logline("connect: %s", strerror(err));
            } else {
                c->state = PLAT_TCP_OPEN;
            }
        }
    }
    if (detail)
        *detail = c->detail;
    return c->state;
}

int plat_tcp_read(int id, uint8_t *buf, int max)
{
    model_conn_t *c = conn_of(id);
    if (!c || c->fd < 0 || c->state != PLAT_TCP_OPEN)
        return PLAT_ERR;
    if (g_rate) {
        uint32_t now = plat_ms();
        c->tokens += (double)(now - c->tokens_t) * (double)g_rate / 1000.0;
        c->tokens_t = now;
        double cap = (double)g_rate / 4 < 1 ? 1 : (double)g_rate / 4;
        if (c->tokens > cap)
            c->tokens = cap;
        if (c->tokens < 1)
            return 0;
        if ((double)max > c->tokens)
            max = (int)c->tokens;
    }
    ssize_t n = recv(c->fd, buf, (size_t)max, 0);
    if (n > 0) {
        if (g_rate)
            c->tokens -= (double)n;
        return (int)n;
    }
    if (n == 0)
        return PLAT_EOF;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return 0;
    c->detail = errno;
    return PLAT_ERR;
}

int plat_tcp_write(int id, const uint8_t *buf, int len)
{
    model_conn_t *c = conn_of(id);
    if (!c || c->fd < 0 || c->state != PLAT_TCP_OPEN)
        return PLAT_ERR;
    ssize_t n = send(c->fd, buf, (size_t)len, 0);
    if (n >= 0)
        return (int)n;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return 0;
    c->detail = errno;
    return PLAT_ERR;
}

void plat_tcp_close(int id)
{
    model_conn_t *c = conn_of(id);
    if (!c)
        return;
    if (c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    c->state = PLAT_TCP_FAILED;
    g_conn_used[id] = 0;
}

/* ---------------- UDP ---------------- */

static struct {
    int used;
    int fd;
    int state;                  /* PLAT_TCP_OPEN, DNS_FAILED, FAILED */
    int32_t detail;
    int has_dest;
    struct sockaddr_in dest;
    double tokens;              /* --rate */
    uint32_t tokens_t;
    /* --latency-ms, --power-save-ms: datagrams in, each with the time it is due */
    int qn, qhead;
    uint32_t qlast;
    struct {
        uint32_t due;
        int len;
        uint8_t ip[4];
        uint16_t port;
        uint8_t d[2048];
    } q[16];
} g_udp[PLAT_UDP_MAX];

/* --loss-pct: the same datagrams lost every run */
static int udp_lost(void)
{
    static uint32_t x = 0x2545F491u;
    if (!g_loss_pct)
        return 0;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x % 100u < g_loss_pct;
}

/* --power-save-ms: up to that long, while power save is on */

static uint32_t udp_delay(void)
{
    static uint32_t x = 0x9E3779B9u;
    uint32_t d = g_latency_ms;
    if (g_ps_ms && g_power_save) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        d += x % (g_ps_ms + 1);
    }
    return d;
}

/* resolves host for socket u; 0 ok */
static int udp_resolve(int id, const char *host, uint16_t port)
{
    if (!allowed(host)) {
        logline("udp %s:%u: not allowed (use --allow)", host, port);
        g_udp[id].state = PLAT_TCP_FAILED;
        return -1;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    char ps[8];
    snprintf(ps, sizeof ps, "%u", port);
    int e = getaddrinfo(host, ps, &hints, &res);
    if (e || !res) {
        logline("dns %s: %s", host, gai_strerror(e));
        g_udp[id].state = PLAT_TCP_DNS_FAILED;
        g_udp[id].detail = e;
        return -1;
    }
    memcpy(&g_udp[id].dest, res->ai_addr, sizeof g_udp[id].dest);
    freeaddrinfo(res);
    g_udp[id].has_dest = 1;
    g_udp[id].state = PLAT_TCP_OPEN;
    return 0;
}

int plat_udp_open(const char *host, uint16_t port, uint16_t lport)
{
    int id = -1;
    for (int i = 0; i < PLAT_UDP_MAX; i++)
        if (!g_udp[i].used) {
            id = i;
            break;
        }
    if (id < 0)
        return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    set_nonblock(fd);
    if (lport) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons(lport);
        if (bind(fd, (struct sockaddr *)&a, sizeof a))
            logline("udp: port %u is taken here, using another", lport);
    }
    memset(&g_udp[id], 0, sizeof g_udp[id]);
    g_udp[id].used = 1;
    g_udp[id].fd = fd;
    g_udp[id].tokens_t = plat_ms();
    g_udp[id].state = PLAT_TCP_OPEN;
    if (host)
        udp_resolve(id, host, port);
    return id;
}

int plat_udp_state(int id, int32_t *detail)
{
    if (id < 0 || id >= PLAT_UDP_MAX || !g_udp[id].used)
        return PLAT_TCP_FAILED;
    if (detail)
        *detail = g_udp[id].detail;
    return g_udp[id].state;
}

void plat_udp_dest(int id, const char *host, const uint8_t ip[4], uint16_t port)
{
    if (id < 0 || id >= PLAT_UDP_MAX || !g_udp[id].used)
        return;
    if (host) {
        udp_resolve(id, host, port);
        return;
    }
    memset(&g_udp[id].dest, 0, sizeof g_udp[id].dest);
    g_udp[id].dest.sin_family = AF_INET;
    g_udp[id].dest.sin_port = htons(port);
    memcpy(&g_udp[id].dest.sin_addr, ip, 4);
    g_udp[id].has_dest = 1;
    g_udp[id].state = PLAT_TCP_OPEN;
}

int plat_udp_send(int id, const uint8_t *buf, int len)
{
    if (id < 0 || id >= PLAT_UDP_MAX || !g_udp[id].used)
        return PLAT_ERR;
    if (!g_udp[id].has_dest || g_udp[id].state != PLAT_TCP_OPEN)
        return 0;
    if (udp_lost()) {
        logline("udp: a datagram out lost (--loss-pct)");
        return len;
    }
    ssize_t n = sendto(g_udp[id].fd, buf, (size_t)len, 0, (struct sockaddr *)&g_udp[id].dest,
                       sizeof g_udp[id].dest);
    if (n >= 0)
        return len;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ENOBUFS)
        return 0;
    g_udp[id].detail = errno;
    return PLAT_ERR;
}

static int udp_take(int id, uint8_t *buf, int max, uint8_t ip[4], uint16_t *port);

int plat_udp_recv(int id, uint8_t *buf, int max, uint8_t ip[4], uint16_t *port)
{
    if (id < 0 || id >= PLAT_UDP_MAX || !g_udp[id].used)
        return 0;
    if (!g_latency_ms && !g_ps_ms) {
        for (;;) {
            int n = udp_take(id, buf, max, ip, port);
            if (n <= 0 || !udp_lost())
                return n;
            logline("udp: a datagram in lost (--loss-pct)");
        }
    }
    /* everything that has come, into the queue with the time each is due
     * (in order: none is due before the one ahead of it) */
    uint32_t now = plat_ms();
    for (;;) {
        if (g_udp[id].qn == 16)
            break;
        int at = (g_udp[id].qhead + g_udp[id].qn) % 16;
        int n = udp_take(id, g_udp[id].q[at].d, sizeof g_udp[id].q[at].d, g_udp[id].q[at].ip, &g_udp[id].q[at].port);
        if (n <= 0)
            break;
        if (udp_lost()) {
            logline("udp: a datagram in lost (--loss-pct)");
            continue;
        }
        uint32_t due = now + udp_delay();
        if (g_udp[id].qn && (int32_t)(due - g_udp[id].qlast) < 0)
            due = g_udp[id].qlast;
        g_udp[id].q[at].due = g_udp[id].qlast = due;
        g_udp[id].q[at].len = n;
        g_udp[id].qn++;
    }
    if (!g_udp[id].qn || (int32_t)(now - g_udp[id].q[g_udp[id].qhead].due) < 0)
        return 0;
    int h = g_udp[id].qhead;
    int n = g_udp[id].q[h].len < max ? g_udp[id].q[h].len : max;
    memcpy(buf, g_udp[id].q[h].d, (size_t)n);
    if (ip)
        memcpy(ip, g_udp[id].q[h].ip, 4);
    if (port)
        *port = g_udp[id].q[h].port;
    g_udp[id].qhead = (h + 1) % 16;
    g_udp[id].qn--;
    return n;
}

/* a datagram from the socket, as --rate allows */
static int udp_take(int id, uint8_t *buf, int max, uint8_t ip[4], uint16_t *port)
{
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    if (g_rate) {
        /* a datagram comes when the bucket holds its size (at least
         * one datagram's worth: 1500 bytes) */
        uint32_t now = plat_ms();
        g_udp[id].tokens += (double)(now - g_udp[id].tokens_t) * (double)g_rate / 1000.0;
        g_udp[id].tokens_t = now;
        double cap = (double)g_rate / 4 < 1500 ? 1500 : (double)g_rate / 4;
        if (g_udp[id].tokens > cap)
            g_udp[id].tokens = cap;
        uint8_t peek[2048];
        ssize_t k = recv(g_udp[id].fd, peek, sizeof peek, MSG_PEEK);
        if (k < 0 || (double)k > g_udp[id].tokens)
            return 0;
        g_udp[id].tokens -= (double)k;
    }
    ssize_t n = recvfrom(g_udp[id].fd, buf, (size_t)max, 0, (struct sockaddr *)&from, &fl);
    if (n < 0)
        return 0;
    if (ip)
        memcpy(ip, &from.sin_addr, 4);
    if (port)
        *port = ntohs(from.sin_port);
    return (int)n;
}

void plat_udp_close(int id)
{
    if (id < 0 || id >= PLAT_UDP_MAX || !g_udp[id].used)
        return;
    close(g_udp[id].fd);
    g_udp[id].used = 0;
}

int plat_map_url(const char *url, char *out, int outsz)
{
    for (int i = 0; i < g_nmaps; i++) {
        size_t k = strlen(g_maps[i].from);
        if (strncmp(url, g_maps[i].from, k) == 0) {
            int n = snprintf(out, (size_t)outsz, "%s%s", g_maps[i].to, url + k);
            if (n < 0 || n >= outsz)
                return 0;
            logline("map %s -> %s", url, out);
            return 1;
        }
    }
    return 0;
}

/* ---------------- setup mode: a pretend network, a real web server ---------------- */

static struct {
    int on;
    int listen_fd;
    int fd[PLAT_SRV_MAX];
    int phones;
    char host[32];
    int conns;                  /* how many at once */
    int web;                    /* Transmit Files' page, not setup's */
    uint64_t got[PLAT_SRV_MAX]; /* bytes from each (--send-drop) */
    uint32_t ready_at[PLAT_SRV_MAX];    /* --send-latency-ms */
    uint64_t rate_bytes;
    uint32_t rate_t0;
} g_ap = { 0, -1, { -1, -1, -1, -1, -1, -1 }, 0, "", PLAT_AP_CONNS, 0, {0}, {0}, 0, 0 };

/* listen on 127.0.0.1, and nowhere else */
static int listen_local(int port, const char *who)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd >= 0)
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 8) != 0) {
        logline("%s: can't listen on port %d: %s", who, port, strerror(errno));
        if (fd >= 0)
            close(fd);
        return -1;
    }
    set_nonblock(fd);
    return fd;
}

static void drop_conns(void)
{
    for (int i = 0; i < PLAT_SRV_MAX; i++)
        if (g_ap.fd[i] >= 0) {
            close(g_ap.fd[i]);
            g_ap.fd[i] = -1;
        }
    if (g_ap.listen_fd >= 0) {
        close(g_ap.listen_fd);
        g_ap.listen_fd = -1;
    }
}

int plat_radio_missing(void)
{
    return g_no_radio;
}

int plat_ap_start(const char *ssid, const char *password)
{
    (void)password;                 /* not logged: it's the setup network's, but still */
    if (g_no_radio)
        return -1;
    g_ap.on = 1;
    g_ap.phones = 0;
    logline("setup: network %s up", ssid);
    g_ap.conns = PLAT_AP_CONNS;
    if (g_setup_port && g_ap.listen_fd < 0 && (g_ap.listen_fd = listen_local(g_setup_port, "setup")) < 0) {
        g_ap.on = 0;
        return -1;
    }
    return 0;
}

void plat_ap_stop(void)
{
    if (!g_ap.web)
        drop_conns();
    if (g_ap.on)
        logline("setup: network down");
    g_ap.on = 0;
    g_ap.phones = 0;
}

int plat_ap_clients(void)
{
    return g_ap.on ? g_ap.phones : 0;
}

const char *plat_ap_host(void)
{
    if (g_setup_port)
        snprintf(g_ap.host, sizeof g_ap.host, "127.0.0.1:%d", g_setup_port);
    else
        snprintf(g_ap.host, sizeof g_ap.host, "192.168.4.1");
    return g_ap.host;
}

/* ---------------- Transmit Files' page ---------------- */

int plat_web_start(void)
{
    if (!g_send_port || g_ap.on || g_ap.web)
        return -1;
    g_ap.listen_fd = listen_local(g_send_port, "send");
    if (g_ap.listen_fd < 0)
        return -1;
    g_ap.conns = PLAT_SRV_MAX;
    g_ap.web = 1;
    logline("send: listening on 127.0.0.1:%d", g_send_port);
    return 0;
}

void plat_web_stop(void)
{
    if (!g_ap.web)
        return;
    drop_conns();
    g_ap.web = 0;
    logline("send: closed");
}

void plat_web_host(const uint8_t ip[4], char *out, int max)
{
    (void)ip;
    if (g_send_shown)
        snprintf(out, (size_t)max, "%s", g_send_shown);
    else
        snprintf(out, (size_t)max, "127.0.0.1:%d", g_send_port);
}

/* multicast: a line in the log, and nothing on any network. With --mdns-port N
 * the group is a pretend one: what is sent goes to 127.0.0.1:N, and what
 * comes from there is as if from port 5353. */
static int g_mdns_port, g_mc_fd = -1;

int plat_mcast_open(void)
{
    if (!g_mdns_port)
        return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)g_mdns_port);
    g_mc_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_mc_fd < 0 || connect(g_mc_fd, (struct sockaddr *)&a, sizeof a))
        die("--mdns-port: no socket");
    set_nonblock(g_mc_fd);
    return 0;
}

int plat_mcast_send(const uint8_t *buf, int len, const uint8_t to[4], uint16_t port)
{
    (void)to;
    (void)port;
    if (g_mc_fd < 0) {
        logline("mdns: %d bytes (not sent: the model)", len);
        return len;
    }
    return (int)send(g_mc_fd, buf, (size_t)len, 0);
}

int plat_mcast_recv(uint8_t *buf, int max, uint8_t from[4], uint16_t *port)
{
    static const uint8_t lo[4] = { 127, 0, 0, 1 };
    if (g_mc_fd < 0)
        return 0;
    ssize_t n = recv(g_mc_fd, buf, (size_t)max, 0);
    if (n <= 0)
        return 0;
    memcpy(from, lo, 4);
    *port = 5353;
    return (int)n;
}

void plat_mcast_close(void)
{
    if (g_mc_fd >= 0)
        close(g_mc_fd);
    g_mc_fd = -1;
}

int plat_srv_accept(void)
{
    if (g_ap.listen_fd < 0)
        return -1;
    int slot = -1;
    for (int i = 0; i < g_ap.conns; i++)
        if (g_ap.fd[i] < 0) {
            slot = i;
            break;
        }
    if (slot < 0)
        return -1;
    int fd = accept(g_ap.listen_fd, NULL, NULL);
    if (fd < 0)
        return -1;
    set_nonblock(fd);
    g_ap.fd[slot] = fd;
    g_ap.got[slot] = 0;
    g_ap.ready_at[slot] = plat_ms();
    g_ap.phones = 1;                /* someone is on the network */
    return slot;
}

int plat_srv_read(int id, uint8_t *buf, int max)
{
    if (id < 0 || id >= PLAT_SRV_MAX || g_ap.fd[id] < 0)
        return PLAT_ERR;
    if (g_ap.web) {
        uint32_t now = plat_ms();
        if (g_send_rate) {              /* all browsers together, in steps of 20 ms */
            if (pw_since(now, g_ap.rate_t0) >= 20) {
                g_ap.rate_t0 = now;
                g_ap.rate_bytes = 0;
            }
            uint64_t most = g_send_rate / 50 + 1;
            if (g_ap.rate_bytes >= most)
                return 0;
            if ((uint64_t)max > most - g_ap.rate_bytes)
                max = (int)(most - g_ap.rate_bytes);
        }
        if (g_send_latency && (int32_t)(now - g_ap.ready_at[id]) < 0)
            return 0;
        if (g_send_drop && g_ap.got[id] >= g_send_drop) {
            logline("send: cut connection %d after %llu bytes", id, (unsigned long long)g_ap.got[id]);
            return PLAT_ERR;
        }
    }
    ssize_t n = read(g_ap.fd[id], buf, (size_t)max);
    if (n > 0) {
        g_ap.got[id] += (uint64_t)n;
        g_ap.rate_bytes += (uint64_t)n;
        g_ap.ready_at[id] = plat_ms() + g_send_latency;
    }
    if (n == 0)
        return PLAT_EOF;
    if (n < 0)
        return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : PLAT_ERR;
    return (int)n;
}

int plat_srv_write(int id, const uint8_t *buf, int len)
{
    if (id < 0 || id >= PLAT_SRV_MAX || g_ap.fd[id] < 0)
        return PLAT_ERR;
    ssize_t n = write(g_ap.fd[id], buf, (size_t)len);
    if (n < 0)
        return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : PLAT_ERR;
    return (int)n;
}

void plat_srv_close(int id)
{
    if (id < 0 || id >= PLAT_SRV_MAX || g_ap.fd[id] < 0)
        return;
    shutdown(g_ap.fd[id], SHUT_WR);
    close(g_ap.fd[id]);
    g_ap.fd[id] = -1;
}

void plat_random(uint8_t *buf, int n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(buf, 1, (size_t)n, f) != (size_t)n)
        die("no /dev/urandom");
    fclose(f);
}

/* ---------------- the terminal's "net" ---------------- */

const char *plat_chip(void)
{
    return "none (the Mac model)";
}

void plat_net_text(void (*out)(const char *line))
{
    char line[120];
    out("netif    this computer's network (no routes in the model)");
    int tcp = 0, udp = 0;
    for (int i = 0; i < PLAT_TCP_MAX; i++)
        if (g_conn_used[i]) {
            tcp++;
            snprintf(line, sizeof line, "tcp %2d   %s", i, g_conns[i].state == PLAT_TCP_RESOLVING ? "resolving" :
                     g_conns[i].state == PLAT_TCP_CONNECTING ? "connecting" : g_conns[i].state == PLAT_TCP_OPEN ? "open" :
                     g_conns[i].state == PLAT_TCP_DNS_FAILED ? "dns failed" : "failed");
            out(line);
        }
    for (int i = 0; i < PLAT_UDP_MAX; i++)
        if (g_udp[i].used) {
            udp++;
            snprintf(line, sizeof line, "udp %2d   %d datagrams unread", i, g_udp[i].qn);
            out(line);
        }
    snprintf(line, sizeof line, "slots    tcp %d of %d, udp %d of %d", tcp, PLAT_TCP_MAX, udp, PLAT_UDP_MAX);
    out(line);
}

void plat_board_id(uint8_t id[8])
{
    static const uint8_t b[8] = { 0xE6, 0x61, 0x38, 0x52, 0x83, 0x3A, 0xAB, 0x12 };
    memcpy(id, b, 8);
}

void plat_bootsel(void)
{
    logline("bootsel: leaving for the USB bootloader");
    if (g_bootsel_log) {
        FILE *f = fopen(g_bootsel_log, "a");
        if (f) {
            fputs("bootsel\n", f);
            fclose(f);
        }
    }
    g_bootsel_now = 1;
}

/* ---------------- sessions ---------------- */

/* One plugged-in adapter: until the client goes away (or --cut-after). */
static void session(int in, int out)
{
    g_cin = in;
    g_cout = out;
    g_in_off = g_in_len = 0;
    g_out_len = 0;
    memset(&g_wifi, 0, sizeof g_wifi);
    set_nonblock(in);
    if (out != in)
        set_nonblock(out);
    logline("session: plugged in");
    pw_start();
    for (;;) {
        struct pollfd p[2];
        int np = 0;
        p[np].fd = in;
        p[np].events = g_in_off == g_in_len ? POLLIN : 0;
        p[np].revents = 0;
        np++;
        if (g_out_len) {
            p[np].fd = out;
            p[np].events = POLLOUT;
            p[np].revents = 0;
            np++;
        }
        poll(p, (nfds_t)np, 2);
        if (g_in_off == g_in_len) {
            ssize_t n = read(in, g_in, sizeof g_in);
            if (n == 0)
                break;              /* unplugged */
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                break;
            if (n > 0) {
                g_in_off = 0;
                g_in_len = (size_t)n;
            }
        }
        pw_poll();
        if (g_out_len) {
            ssize_t n = write(out, g_out, g_out_len);
            if (n > 0) {
                memmove(g_out, g_out + n, g_out_len - (size_t)n);
                g_out_len -= (size_t)n;
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                break;
            }
        }
        if (g_bootsel_now) {
            g_bootsel_now = 0;
            break;                  /* gone, as the Pico is when it restarts */
        }
        if (g_cut_after && !g_cut_done && pw_data_sent_total() >= g_cut_after) {
            g_cut_done = 1;
            logline("cut: dropping the client after %llu body bytes", (unsigned long long)pw_data_sent_total());
            break;
        }
    }
    pw_stop();
    plat_ap_stop();
    logline("session: unplugged");
}

static char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    size_t cap = 4096, n = 0;
    char *b = malloc(cap);
    size_t k;
    while (b && (k = fread(b + n, 1, cap - n, f)) > 0) {
        n += k;
        if (n == cap) {
            char *nb = realloc(b, cap *= 2);
            if (!nb) {
                free(b);
                b = NULL;
            }
            b = nb;
        }
    }
    fclose(f);
    *len = n;
    return b;
}

int main(int argc, char **argv)
{
    const char *sock = NULL, *ca = NULL, *logpath = NULL, *act_as = NULL, *online = NULL;
    int use_stdio = 0;
    g_t0 = plat_ms();
    memset(g_mem_rec, 0xFF, sizeof g_mem_rec);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
#define NEED() do { if (!v) die("%s needs a value", a); i++; } while (0)
        if (!strcmp(a, "--socket")) { NEED(); sock = v; }
        else if (!strcmp(a, "--stdio")) use_stdio = 1;
        else if (!strcmp(a, "--network")) { NEED(); add_network(v); }
        else if (!strcmp(a, "--join-ms")) { NEED(); g_join_ms = (uint32_t)strtoul(v, NULL, 10); }
        else if (!strcmp(a, "--creds")) { NEED(); g_creds_file = v; }
        else if (!strcmp(a, "--online")) { NEED(); online = v; }
        else if (!strcmp(a, "--latency-ms")) { NEED(); g_latency_ms = (uint32_t)strtoul(v, NULL, 10); }
        else if (!strcmp(a, "--loss-pct")) { NEED(); g_loss_pct = (uint32_t)strtoul(v, NULL, 10); if (g_loss_pct > 100) die("--loss-pct: 0 to 100"); }
        else if (!strcmp(a, "--power-save-ms")) { NEED(); g_ps_ms = (uint32_t)strtoul(v, NULL, 10); }
        else if (!strcmp(a, "--map")) {
            NEED();
            const char *eq = strchr(v, '=');
            if (!eq || eq == v || !eq[1])
                die("--map wants FROM=TO");
            if (g_nmaps >= 32)
                die("too many --map");
            g_maps[g_nmaps].from = strndup(v, (size_t)(eq - v));
            g_maps[g_nmaps].to = strdup(eq + 1);
            g_nmaps++;
        }
        else if (!strcmp(a, "--allow")) { NEED(); if (g_nallow < 64) g_allow[g_nallow++] = v; }
        else if (!strcmp(a, "--ca")) { NEED(); ca = v; }
        else if (!strcmp(a, "--cut-after")) { NEED(); g_cut_after = strtoull(v, NULL, 10); }
        else if (!strcmp(a, "--rate")) { NEED(); g_rate = strtoull(v, NULL, 10); }
        else if (!strcmp(a, "--log")) { NEED(); logpath = v; }
        else if (!strcmp(a, "--setup-port")) { NEED(); g_setup_port = atoi(v); }
        else if (!strcmp(a, "--no-radio")) g_no_radio = 1;
        else if (!strcmp(a, "--fw-version")) { NEED(); pw_opt_version = v; }
        else if (!strcmp(a, "--protocol1")) pw_opt_protocol1 = 1;
        else if (!strcmp(a, "--mdns-port")) { NEED(); g_mdns_port = atoi(v); }
        else if (!strcmp(a, "--send-port")) { NEED(); g_send_port = atoi(v); }
        else if (!strcmp(a, "--send-rate")) { NEED(); g_send_rate = strtoull(v, NULL, 10); }
        else if (!strcmp(a, "--send-latency-ms")) { NEED(); g_send_latency = (uint32_t)atoi(v); }
        else if (!strcmp(a, "--send-shown")) { NEED(); g_send_shown = v; }
        else if (!strcmp(a, "--send-drop")) { NEED(); g_send_drop = strtoull(v, NULL, 10); }
        else if (!strcmp(a, "--act-as")) { NEED(); act_as = v; }
        else if (!strcmp(a, "--bootsel-log")) { NEED(); g_bootsel_log = v; }
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { fputs(USAGE, stdout); return 0; }
        else die("unknown option %s (try --help)", a);
#undef NEED
    }
    if (!sock == !use_stdio)
        die("give --socket PATH or --stdio (try --help)");
    if (act_as) {
        if (!strcmp(act_as, "0.1.0"))
            pw_opt_protocol1 = 1;
        else if (!strcmp(act_as, "0.2.0"))
            pw_opt_features = PW_FEAT_SETUP | PW_FEAT_BOOTSEL;
        else if (!strcmp(act_as, "0.2.1"))
            pw_opt_features = PW_FEAT_SETUP | PW_FEAT_BOOTSEL | PW_FEAT_FUJI | PW_FEAT_TNFS;
        else if (!strcmp(act_as, "0.2.2") || !strcmp(act_as, "0.2.3"))
            pw_opt_features = PW_FEATURES & ~(PW_FEAT_JSON | PW_FEAT_SEND | PW_FEAT_SEND_GET | PW_FEAT_PRINT);
        else if (!strcmp(act_as, "0.2.4"))
            pw_opt_features = PW_FEATURES & ~(PW_FEAT_SEND | PW_FEAT_SEND_GET | PW_FEAT_PRINT);
        else if (!strcmp(act_as, "0.3.0"))
            pw_opt_features = PW_FEATURES & ~(PW_FEAT_SEND_GET | PW_FEAT_PRINT);
        else if (!strcmp(act_as, "0.4.0"))
            pw_opt_features = PW_FEATURES & ~PW_FEAT_PRINT;
        else
            die("--act-as: 0.1.0, 0.2.0, 0.2.1, 0.2.2, 0.2.3, 0.2.4, 0.3.0 or 0.4.0, not %s", act_as);
        if (!pw_opt_version)
            pw_opt_version = act_as;
    }
    if (g_nnets == 0) {
        add_network("ParrotNet:parrot123:-45");
        add_network("Cafe Free::-70");
        add_network("Neighbour:secret99:-82");
    }
    if (online) {
        /* saved as JOIN with save would save it, in memory or --creds */
        for (int i = 0; i < g_nnets; i++)
            if ((size_t)g_nets[i].ssid_len == strlen(online) && !memcmp(g_nets[i].ssid, online, strlen(online)))
                g_online = i;
        if (g_online < 0)
            die("--online %s: not one of the networks (--network)", online);
        pw_creds_t c;
        memset(&c, 0, sizeof c);
        c.ssid_len = (uint8_t)g_nets[g_online].ssid_len;
        memcpy(c.ssid, g_nets[g_online].ssid, c.ssid_len);
        c.pw_len = (uint8_t)g_nets[g_online].pw_len;
        memcpy(c.pw, g_nets[g_online].pw, c.pw_len);
        uint8_t rec[PW_CREDS_REC];
        pw_creds_pack(&c, rec);
        if (plat_creds_save(rec, PW_CREDS_REC))
            die("--online: can't save to %s", g_creds_file);
    }
    if (logpath) {
        g_log = fopen(logpath, "a");
        if (!g_log)
            die("can't open %s: %s", logpath, strerror(errno));
    }
    signal(SIGPIPE, SIG_IGN);
    if (pw_tls_missing())
        logline("tls: %s", pw_tls_missing());
    else if (pw_tls_init())
        die("TLS setup failed");
    if (ca) {
        size_t n = 0;
        char *pem = read_file(ca, &n);
        if (!pem)
            die("can't read %s", ca);
        if (pw_tls_add_ca_pem(pem, n))
            die("%s: not a usable PEM certificate (or no TLS)", ca);
        free(pem);
        logline("tls: added a root from --ca");
    }

    if (use_stdio) {
        session(0, 1);
        return 0;
    }

    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    if (strlen(sock) >= sizeof sa.sun_path)
        die("socket path too long (%zu bytes, the limit is %zu)", strlen(sock), sizeof sa.sun_path - 1);
    strcpy(sa.sun_path, sock);
    unlink(sock);
    int ls = socket(AF_UNIX, SOCK_STREAM, 0);
    if (ls < 0 || bind(ls, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(ls, 4) != 0)
        die("can't listen on %s: %s", sock, strerror(errno));
    logline("listening on the socket");
    for (;;) {
        int c = accept(ls, NULL, NULL);
        if (c < 0) {
            if (errno == EINTR)
                continue;
            die("accept: %s", strerror(errno));
        }
        session(c, c);
        close(c);
    }
}
