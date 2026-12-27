/* Inside the core: how the engine (engine.c) and the terminal (text.c) talk. */
#ifndef PW_INT_H
#define PW_INT_H

#include <stdint.h>
#include <stddef.h>
#include "pw_url.h"

/* who asked: the binary host (with its tag) or the terminal */
typedef struct {
    uint8_t text;
    uint8_t tag;
    uint8_t setup;      /* the setup page (setup.c) */
} pw_who_t;

typedef struct {
    uint8_t state, reason;
    int8_t rssi;
    uint8_t saved;
    uint8_t ip[4];
    uint8_t ssid_len;
    uint8_t ssid[32];
} pw_status_t;

typedef struct {
    int8_t rssi;
    uint8_t secure;
    uint8_t channel;
    uint8_t ssid_len;
    uint8_t ssid[32];
} pw_net_t;

/* engine.c */
void pw_out_text(const char *s);
void pw_out_textn(const char *s, size_t n);
void pw_status_get(pw_status_t *s);
void pw_status_peek(pw_status_t *s);   /* without the signal (no ioctl) */
void pw_req_scan(pw_who_t w);
void pw_req_join(pw_who_t w, const uint8_t *ssid, int ssid_len, const uint8_t *pw, int pw_len, int save);
void pw_req_forget(pw_who_t w);
void pw_req_get(pw_who_t w, uint32_t window, const char *url, size_t n);
void pw_req_cancel(void);
int  pw_get_running(void);      /* 0 none, 1 binary, 2 terminal */
int  pw_send_frame(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n);
void pw_req_bootsel(pw_who_t w);
uint16_t pw_features(void);
int  pw_scan_running(void);
/* a scan for setup's page: joins one that runs, else starts one if it
 * can; 0 if it couldn't (busy: setup asks again later) */
int  pw_scan_for_setup(void);
size_t pw_status_block(uint8_t *p, const pw_status_t *s);

/* setup.c: setup mode (PROTOCOL.md "Setup") */
void pw_setup_reset(void);
void pw_setup_start(pw_who_t w);
void pw_setup_stop(pw_who_t w);
void pw_setup_poll(uint32_t now);
int  pw_setup_on(void);
void pw_setup_scan_done(const pw_net_t *nets, int n);
void pw_setup_busy(void);
void pw_setup_host_gone(void);
void pw_setup_join_end(int reason, const uint8_t *ssid, int len);
/* a GET from http(s) (tnfs = 0) or TNFS (tnfs = 1) */
void pw_req_get_src(pw_who_t w, uint32_t window, const char *url, size_t n, int tnfs);
/* for pw_fuji.c: a frame to the host (0, or -1 if there was no room) */
int  pw_send(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n);
void pw_send_error(uint8_t tag, uint8_t code, uint8_t type);
int  pw_online(void);           /* joined, with an address */
/* WIFI_INFO's reply (PROTOCOL.md "Wi-Fi details"), PW_WIFI_INFO_LEN bytes */
#define PW_WIFI_INFO_LEN 35
void pw_wifi_info(uint8_t *r);
/* the radio's power save: 0 done, 1 no radio, 2 the chip said no */
int  pw_power_save(int on);
int  pw_power_save_on(void);

/* The page's connections, setup's or Transmit Files': the two are never on
 * together, so they share the memory (setup.c has it). Each clears it as
 * it starts. */
#define PW_WEB_MEM 40448u
extern uint64_t pw_web_mem[PW_WEB_MEM / 8];

/* send.c: Transmit Files' page (PROTOCOL.md "Send") */
void pw_send_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n);
void pw_send_poll(uint32_t now);
void pw_send_heard(uint32_t now);   /* a frame came from the cart */
void pw_send_off(const char *why);  /* stop serving, if it is */
int  pw_send_on(void);
int  pw_send_moving(uint32_t now);  /* bytes of a file just went by: the LED */
int  pw_busy_for_send(void);        /* a GET, a join or a scan runs */
size_t pw_out_room(void);           /* the largest payload pw_send_frame() takes now */
/* print.c: printing (PROTOCOL.md "Print") */
void pw_print_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n);
void pw_print_poll(uint32_t now);
int  pw_print_moving(uint32_t now); /* a page is on its way: the LED */
void pw_print_off(void);
/* the page (page.c, made by tools/mkpage.py) */
extern const char pw_page[];
extern const uint32_t pw_page_len;
extern const char pw_page_csp[];

/* text.c */
void pw_text_init(void);
void pw_text_byte(uint8_t b);
int  pw_text_active(void);
void pw_text_busy(void);
void pw_text_scan_done(const pw_net_t *nets, int n);
void pw_text_join_done(int reason, const pw_status_t *st);
void pw_text_forget_done(void);
void pw_text_get_redirect(int n, const pw_url_t *u);
void pw_text_get_head(int status, int64_t length);
void pw_text_dir_done(void);    /* the terminal's dir ended (its lines are out) */
void pw_text_get_end(int result, int status, int32_t detail, uint64_t bytes,
                     uint32_t ms_connect, uint32_t ms_body, const uint8_t sha[32]);
void pw_text_wifi_event(const pw_status_t *st);
void pw_text_setup_started(int result, const char *ssid, const char *password, const char *host);
void pw_text_setup_event(int phase, int reason, int phones, const uint8_t *ssid, int ssid_len);

/* Splits a command line into words in place: spaces separate words,
 * "double quotes" keep spaces, \" and \\ work inside quotes. s needs room
 * for n + 1 bytes. Returns the word count, or -1 (an open quote, or more
 * than max words). */
int pw_split(char *s, int n, char **argv, int max);

#endif
