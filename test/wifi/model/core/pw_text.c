/* The terminal: bytes outside frames are typing. Echo, Backspace, Return
 * runs the line, Ctrl-C stops a get. Answers are lines of text. */
#include "pw.h"
#include "pw_int.h"
#include "pw_plat.h"
#include "pw_sha256.h"
#include "pw_tnfsdir.h"
#include <string.h>
#include <stdio.h>

#define LINE_MAX_LEN 1100

static char s_line[LINE_MAX_LEN + 1];
static size_t s_len;
static uint8_t s_active;    /* someone has typed since the start */
static uint8_t s_last_cr;
static uint8_t s_esc;       /* inside an escape sequence (arrow keys) */
static uint8_t s_waiting;   /* a command runs: the prompt comes when it ends */

static const char HELP[] =
    "help                    the commands\r\n"
    "version                 the firmware version\r\n"
    "status                  the Wi-Fi state, the network, its signal and the IP address\r\n"
    "scan                    the networks in range\r\n"
    "join NAME PASSWORD      join a network and save it (\"quotes\" for spaces)\r\n"
    "join NAME               an open network\r\n"
    "forget                  leave the network and forget it\r\n"
    "get URL                 fetch a URL: its status, redirects, length, speed and SHA-256\r\n"
    "dir tnfs://HOST/FOLDER  list a folder on a TNFS server\r\n"
    "info                    the addresses, gateway, DNS, MAC and BSSID\r\n"
    "net                     the network's insides: route, connections, buffers\r\n"
    "power off               the radio's power save off (lower latency)\r\n"
    "power on                and back on (the default)\r\n"
    "setup                   start the setup network, for a phone to pick the Wi-Fi\r\n"
    "setup stop              stop it\r\n"
    "bootsel                 restart in the USB bootloader, to put a new UF2 on\r\n";

void pw_text_init(void)
{
    s_len = 0;
    s_active = 0;
    s_last_cr = 0;
    s_esc = 0;
    s_waiting = 0;
}

int pw_text_active(void)
{
    return s_active;
}

static void out(const char *s)
{
    pw_out_text(s);
}

static void out_line(const char *s)
{
    out(s);
    out("\r\n");
}

static void prompt(void)
{
    s_waiting = 0;
    out("> ");
}

/* An SSID can be any bytes: show printable ones, \xNN for the rest. */
static void out_ssid(const uint8_t *s, int n)
{
    char buf[32 * 4 + 1];
    size_t k = 0;
    for (int i = 0; i < n; i++) {
        uint8_t c = s[i];
        if (c >= 0x20 && c != 0x7F) {
            buf[k++] = (char)c;     /* UTF-8 passes through */
        } else {
            static const char hex[] = "0123456789abcdef";
            buf[k++] = '\\';
            buf[k++] = 'x';
            buf[k++] = hex[c >> 4];
            buf[k++] = hex[c & 15];
        }
    }
    buf[k] = 0;
    out(buf);
}

static void out_ip(const uint8_t ip[4])
{
    char b[20];
    snprintf(b, sizeof b, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    out(b);
}

static const char *state_word(int st)
{
    switch (st) {
    case PW_ST_NONE: return "no network";
    case PW_ST_JOINING: return "joining";
    case PW_ST_ONLINE: return "online";
    default: return "offline";
    }
}

static const char *reason_words(int r)
{
    switch (r) {
    case PW_RS_NOT_FOUND: return "the network isn't in range";
    case PW_RS_PASSWORD: return "the password is wrong";
    case PW_RS_NO_ADDRESS: return "no IP address came";
    case PW_RS_TIMEOUT: return "it took too long";
    case PW_RS_LOST: return "the connection dropped";
    case PW_RS_CHIP: return "the Wi-Fi chip failed";
    case PW_RS_BAD_REQUEST: return "the name or password is too long or empty";
    default: return "ok";
    }
}

static void out_status(const pw_status_t *s)
{
    char b[48];
    out("state    ");
    out(state_word(s->state));
    if (s->reason) {
        out(" (");
        out(reason_words(s->reason));
        out(")");
    }
    out("\r\nnetwork  ");
    if (s->ssid_len)
        out_ssid(s->ssid, s->ssid_len);
    else
        out("-");
    out(s->saved ? " (saved)" : "");
    if (s->state == PW_ST_ONLINE) {
        snprintf(b, sizeof b, "\r\nsignal   %d dBm\r\naddress  ", s->rssi);
        out(b);
        out_ip(s->ip);
    }
    out("\r\n");
}

static void out_mac(const uint8_t m[6])
{
    char b[24];
    snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    out(b);
}

/* WIFI_INFO's reply, as lines */
static void out_info(const uint8_t *r)
{
    out("mac      ");
    out_mac(r + 2);
    if (!r[1]) {
        out("\r\nnetwork  not known yet (not online)\r\n");
    } else {
        static const char *const names[] = { "address  ", "netmask  ", "gateway  ", "dns      ", "dns 2    " };
        for (int i = 0; i < 5; i++) {
            out("\r\n");
            out(names[i]);
            out_ip(r + 8 + 4 * i);
        }
        out("\r\nbssid    ");
        out_mac(r + 28);
        out("\r\n");
    }
    out(r[34] ? "power    power save on\r\n" : "power    power save off\r\n");
}

void pw_text_dir_done(void)
{
    prompt();
}

void pw_text_busy(void)
{
    out("busy: a get or a join is running\r\n");
    prompt();
}

void pw_text_scan_done(const pw_net_t *nets, int n)
{
    char b[48];
    if (n == 0)
        out("no networks found\r\n");
    for (int i = 0; i < n; i++) {
        snprintf(b, sizeof b, "%4d dBm  ch %2u  %-8s  ", nets[i].rssi, nets[i].channel,
                 nets[i].secure ? "password" : "open");
        out(b);
        out_ssid(nets[i].ssid, nets[i].ssid_len);
        out("\r\n");
    }
    prompt();
}

void pw_text_join_done(int reason, const pw_status_t *st)
{
    if (reason == PW_RS_OK) {
        out("online, address ");
        out_ip(st->ip);
        out(st->saved ? ", saved\r\n" : "\r\n");
    } else {
        out("join failed: ");
        out(reason_words(reason));
        out("\r\n");
    }
    prompt();
}

void pw_text_forget_done(void)
{
    out("forgotten\r\n");
    prompt();
}

void pw_text_wifi_event(const pw_status_t *st)
{
    if (s_waiting)
        return;     /* a join's own answer says it */
    out("\r\nwifi: ");
    out(state_word(st->state));
    if (st->ssid_len) {
        out(", ");
        out_ssid(st->ssid, st->ssid_len);
    }
    if (st->reason) {
        out(" (");
        out(reason_words(st->reason));
        out(")");
    }
    out("\r\n");
    out("> ");
    pw_out_textn(s_line, s_len);    /* what was typed so far */
}

void pw_text_setup_started(int result, const char *ssid, const char *password, const char *host)
{
    if (result == PW_SU_NO_RADIO) {
        out("no Wi-Fi chip: this is a Pico 2, not a Pico 2 W\r\n");
    } else if (result != PW_SU_OK) {
        out("the setup network didn't start\r\n");
    } else {
        out("setup network ");
        out(ssid);
        out(", password ");
        out(password);
        out("\r\njoin it from a phone: its page opens, or go to http://");
        out(host);
        out("/\r\n");
    }
    prompt();
}

void pw_text_setup_event(int phase, int reason, int phones, const uint8_t *ssid, int ssid_len)
{
    static const char *const words[] = { "stopped", "waiting for a phone", "a phone joined",
                                         "the page is open", "joining", "online", "the join failed" };
    char b[48];
    out("\r\nsetup: ");
    out(phase >= 0 && phase <= PW_PH_FAILED ? words[phase] : "?");
    if (ssid_len) {
        out(", ");
        out_ssid(ssid, ssid_len);
    }
    if (phase == PW_PH_FAILED) {
        out(" (");
        out(reason_words(reason));
        out(")");
    }
    if (phase != PW_PH_OFF) {
        snprintf(b, sizeof b, ", %d phone%s", phones, phones == 1 ? "" : "s");
        out(b);
    }
    out("\r\n");
    if (!s_waiting) {
        out("> ");
        pw_out_textn(s_line, s_len);
    }
}

void pw_text_get_redirect(int n, const pw_url_t *u)
{
    static char b[PW_URL_MAX + PW_HOST_MAX + 32];
    char h[24];
    snprintf(h, sizeof h, "redirect %d  ", n);
    out(h);
    if (!pw_url_format(u, b, sizeof b))
        strcpy(b, "(too long)");
    out(b);
    out("\r\n");
}

void pw_text_get_head(int status, int64_t length)
{
    char b[64];
    snprintf(b, sizeof b, "status   %d\r\n", status);
    out(b);
    if (length >= 0)
        snprintf(b, sizeof b, "length   %llu\r\n", (unsigned long long)length);
    else
        snprintf(b, sizeof b, "length   unknown\r\n");
    out(b);
}

/* x.yy from a count of thousandths */
static void fmt_milli(char *b, size_t n, uint64_t v)
{
    snprintf(b, n, "%llu.%02llu", (unsigned long long)(v / 1000), (unsigned long long)(v % 1000 / 10));
}

void pw_text_get_end(int result, int status, int32_t detail, uint64_t bytes,
                     uint32_t ms_connect, uint32_t ms_body, const uint8_t sha[32])
{
    char b[96], t1[24], t2[24];
    if (result == PW_OK) {
        uint64_t ms = ms_body ? ms_body : 1;
        uint64_t kbs10 = bytes * 10000 / 1024 / ms;    /* tenths of KB/s */
        fmt_milli(t1, sizeof t1, ms_body);
        fmt_milli(t2, sizeof t2, ms_connect);
        snprintf(b, sizeof b, "bytes    %llu\r\ntime     %s s (connecting %s s)\r\n",
                 (unsigned long long)bytes, t1, t2);
        out(b);
        snprintf(b, sizeof b, "speed    %llu.%llu KB/s\r\n", (unsigned long long)(kbs10 / 10),
                 (unsigned long long)(kbs10 % 10));
        out(b);
        char hex[65];
        pw_sha256_hex(sha, hex);
        out("sha-256  ");
        out(hex);
        out("\r\n");
    } else if (result == PW_HTTP) {
        snprintf(b, sizeof b, "failed: HTTP %d\r\n", status);
        out(b);
    } else if (result == PW_CANCELLED) {
        snprintf(b, sizeof b, "cancelled after %llu bytes\r\n", (unsigned long long)bytes);
        out(b);
    } else {
        snprintf(b, sizeof b, "failed: %s (detail %ld, 0x%08lx) after %llu bytes\r\n",
                 pw_result_name(result), (long)detail, (unsigned long)(uint32_t)detail,
                 (unsigned long long)bytes);
        out(b);
    }
    prompt();
}

int pw_split(char *s, int n, char **argv, int max)
{
    int i = 0, o = 0, argc = 0;
    for (;;) {
        while (i < n && (s[i] == ' ' || s[i] == '\t'))
            i++;
        if (i >= n)
            break;
        if (argc >= max)
            return -1;
        argv[argc++] = s + o;
        int q = 0;
        while (i < n && (q || (s[i] != ' ' && s[i] != '\t'))) {
            char c = s[i++];
            if (c == '"') {
                q = !q;
                continue;
            }
            if (c == '\\' && q && i < n && (s[i] == '"' || s[i] == '\\'))
                c = s[i++];
            s[o++] = c;
        }
        if (q)
            return -1;
        if (i < n)
            i++;        /* the space after the word: the 0 may land on it */
        s[o++] = 0;
    }
    return argc;
}

static void run_line(void)
{
    char *argv[4];
    s_line[s_len] = 0;
    int argc = pw_split(s_line, (int)s_len, argv, 4);
    s_len = 0;
    pw_who_t w = { 1, 0, 0 };
    if (argc < 0) {
        out("can't read that: check the quotes\r\n");
        prompt();
        return;
    }
    if (argc == 0) {
        prompt();
        return;
    }
    const char *cmd = argv[0];
    if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) {
        out(HELP);
        prompt();
    } else if (!strcmp(cmd, "version")) {
        out("Parrot Wi-Fi " PW_FW_VERSION ", protocol 2, board " PW_BOARD ", chip ");
        out(plat_chip());
        out("\r\n");
        prompt();
    } else if (!strcmp(cmd, "net")) {
        plat_net_text(out_line);
        prompt();
    } else if (!strcmp(cmd, "status")) {
        pw_status_t s;
        pw_status_get(&s);
        out_status(&s);
        prompt();
    } else if (!strcmp(cmd, "scan")) {
        out("scanning...\r\n");
        s_waiting = 1;
        pw_req_scan(w);
    } else if (!strcmp(cmd, "join")) {
        if (argc < 2 || argc > 3) {
            out("join NAME PASSWORD, or join NAME for an open network\r\n");
            prompt();
            return;
        }
        const char *pw = argc == 3 ? argv[2] : "";
        out("joining...\r\n");
        s_waiting = 1;
        pw_req_join(w, (const uint8_t *)argv[1], (int)strlen(argv[1]),
                    (const uint8_t *)pw, (int)strlen(pw), 1);
    } else if (!strcmp(cmd, "forget")) {
        s_waiting = 1;
        pw_req_forget(w);
    } else if (!strcmp(cmd, "setup")) {
        if (argc == 2 && !strcmp(argv[1], "stop")) {
            pw_setup_stop(w);
            prompt();
        } else if (argc == 1) {
            pw_setup_start(w);
        } else {
            out("setup, or setup stop\r\n");
            prompt();
        }
    } else if (!strcmp(cmd, "bootsel")) {
        pw_req_bootsel(w);
    } else if (!strcmp(cmd, "get")) {
        if (argc != 2) {
            out("get URL\r\n");
            prompt();
            return;
        }
        s_waiting = 1;
        pw_req_get(w, 0, argv[1], strlen(argv[1]));
    } else if (!strcmp(cmd, "dir")) {
        if (argc != 2) {
            out("dir tnfs://HOST/FOLDER\r\n");
            prompt();
            return;
        }
        s_waiting = 1;
        pw_tnfsdir_text(argv[1], strlen(argv[1]));
    } else if (!strcmp(cmd, "info")) {
        uint8_t r[PW_WIFI_INFO_LEN];
        pw_wifi_info(r);
        out_info(r);
        prompt();
    } else if (!strcmp(cmd, "power")) {
        if (argc != 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off"))) {
            out("power off, or power on\r\n");
        } else {
            int r = pw_power_save(!strcmp(argv[1], "on"));
            out(r == 1 ? "no Wi-Fi chip\r\n" : r ? "the chip said no\r\n" :
                pw_power_save_on() ? "power save on\r\n" : "power save off\r\n");
        }
        prompt();
    } else {
        out("unknown command: ");
        out(cmd);
        out(" (type help)\r\n");
        prompt();
    }
}

static void erase_last(void)
{
    if (!s_len)
        return;
    /* a whole UTF-8 character */
    while (s_len > 1 && ((uint8_t)s_line[s_len - 1] & 0xC0) == 0x80)
        s_len--;
    s_len--;
    out("\b \b");
}

void pw_text_byte(uint8_t b)
{
    s_active = 1;
    if (s_esc) {        /* ESC [ ... final, or ESC O x: dropped */
        if (s_esc == 1)
            s_esc = (b == '[' || b == 'O') ? 2 : 0;
        else if (b >= 0x40 && b <= 0x7E)
            s_esc = 0;
        return;
    }
    if (b == '\n' && s_last_cr) {
        s_last_cr = 0;
        return;
    }
    s_last_cr = (b == '\r');
    if (b == '\r' || b == '\n') {
        out("\r\n");
        if (s_waiting) {    /* a command is still running */
            s_len = 0;
            return;
        }
        run_line();
        return;
    }
    if (b == 3) {           /* Ctrl-C */
        if (pw_get_running() == 2) {
            pw_req_cancel();
        } else if (pw_tnfsdir_text_running()) {
            pw_tnfsdir_text_stop();
        } else {
            s_len = 0;
            out("^C\r\n");
            if (!s_waiting)
                prompt();
        }
        return;
    }
    if (b == 0x1B) {
        s_esc = 1;
        return;
    }
    if (b == 8 || b == 0x7F) {
        erase_last();
        return;
    }
    if (b < 0x20)
        return;
    if (s_len < LINE_MAX_LEN) {
        s_line[s_len++] = (char)b;
        pw_out_textn((const char *)&b, 1);
    }
}
