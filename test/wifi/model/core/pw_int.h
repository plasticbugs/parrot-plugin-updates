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
void pw_req_scan(pw_who_t w);
void pw_req_join(pw_who_t w, const uint8_t *ssid, int ssid_len, const uint8_t *pw, int pw_len, int save);
void pw_req_forget(pw_who_t w);
void pw_req_get(pw_who_t w, uint32_t window, const char *url, size_t n);
void pw_req_cancel(void);
int  pw_get_running(void);      /* 0 none, 1 binary, 2 terminal */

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
void pw_text_get_end(int result, int status, int32_t detail, uint64_t bytes,
                     uint32_t ms_connect, uint32_t ms_body, const uint8_t sha[32]);
void pw_text_wifi_event(const pw_status_t *st);

/* Splits a command line into words in place: spaces separate words,
 * "double quotes" keep spaces, \" and \\ work inside quotes. s needs room
 * for n + 1 bytes. Returns the word count, or -1 (an open quote, or more
 * than max words). */
int pw_split(char *s, int n, char **argv, int max);

#endif
