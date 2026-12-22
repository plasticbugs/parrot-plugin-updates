/* Inside the FujiNet units: the unit, its buffers, and the HTTP channel
 * (pw_fuji_http.c). */
#ifndef PW_FUJI_INT_H
#define PW_FUJI_INT_H

#include <stdint.h>
#include <stddef.h>
#include "pw_fuji.h"

#define FN_RX_SIZE   4096       /* bytes received and not yet read, per unit */
#define FN_TX_SIZE   2048       /* bytes to send (TCP) or the body to send (HTTP) */
#define FN_HOLD_MS   10000u     /* the longest an answer waits for the network */
#define FN_READ_WAIT_MS 1000u   /* a READ for more than is there waits this long */
#define FN_IDLE_MS   20000u     /* a kept-alive HTTP connection is closed after this */
#define FN_TLS_MAX   2          /* TLS sessions the units may hold at once */
#define FN_JSON_MAX  32768u    /* the largest reply PARSE takes, and the largest value */
#define FN_JSON_TOTAL 49152u   /* the replies and values all the units hold at once */
#define FN_JSON_EOL  0x9B      /* the line ending after a value unless set (Atari's EOL) */

enum { FN_P_NONE, FN_P_TCP, FN_P_UDP, FN_P_HTTP };

/* HTTP methods (from OPEN's mode) */
enum { FN_M_GET, FN_M_POST, FN_M_PUT, FN_M_DELETE };

/* HTTP channel modes (command 0x4D) */
enum { FN_CH_BODY, FN_CH_COLLECT, FN_CH_GET_HEADERS, FN_CH_SET_HEADERS, FN_CH_POST_DATA };

typedef struct fn_http fn_http_t;
typedef struct fn_json fn_json_t;

typedef struct {
    uint8_t proto;              /* FN_P_* */
    uint8_t num;                /* 1 to 8 */
    uint8_t mode, trans;        /* OPEN's two parameters */
    uint8_t err;                /* the status STATUS reports when not 1 */
    uint8_t last_cr;            /* read translation: the last byte was a CR */
    int id;                     /* TCP connection or UDP socket */
    uint8_t net_state;          /* TCP/UDP: 0 opening, 1 open, 2 closed by the server, 3 broken */
    uint32_t t_open;            /* when OPEN started */

    /* received, not yet read (UDP: datagrams, each a u16 length first) */
    uint8_t rx[FN_RX_SIZE];
    uint16_t rx_head, rx_len;
    uint16_t udp_count;         /* UDP: datagrams waiting */

    /* to send */
    uint8_t tx[FN_TX_SIZE];
    uint16_t tx_len;

    /* an answer that waits */
    uint8_t pend;               /* the command, 0 if none */
    uint8_t pend_tag;
    uint16_t pend_len;
    uint32_t pend_since;

    /* the 0xC8 event */
    uint8_t ev_sent;
    uint8_t ev_conn;

    fn_http_t *http;
    fn_json_t *json;            /* JSON channel mode ($FC 1); NULL in protocol mode */
} fn_unit_t;

/* pw_fuji.c */
size_t fn_rx_free(const fn_unit_t *u);
/* Puts received bytes in, translated; returns how many of in it took. */
size_t fn_rx_put(fn_unit_t *u, const uint8_t *in, size_t n);
size_t fn_rx_get(fn_unit_t *u, uint8_t *out, size_t n);
/* Translates bytes to send (EOL to CR, LF or CR LF); returns the length. */
size_t fn_trans_out(uint8_t trans, const uint8_t *in, size_t n, uint8_t *out);
uint8_t fn_http_status_code(int http_status);
void fn_log(const fn_unit_t *u, const char *what);

/* pw_fuji_http.c: an HTTP channel on a unit */
/* url (n bytes, after "N:") with OPEN's mode. FN_OK, or why not. */
int  fn_http_open(fn_unit_t *u, const char *url, size_t n, uint32_t now);
void fn_http_close(fn_unit_t *u);
/* Moves the connection, request and body along. */
void fn_http_poll(fn_unit_t *u, uint32_t now);
/* The request goes now (or as soon as connected): the first STATUS or
 * READ in BODY or GET HEADERS mode, or CLOSE after a write. */
void fn_http_fire(fn_unit_t *u, uint32_t now);
int  fn_http_fired(const fn_unit_t *u);
/* 1 when STATUS can answer: the body is in or the buffer full, the header
 * is in (GET HEADERS), or it failed */
int  fn_http_ready(const fn_unit_t *u);
/* STATUS: bytes waiting, connected, status */
void fn_http_status(fn_unit_t *u, uint16_t *waiting, uint8_t *connected, uint8_t *err);
/* WRITE: FN_OK or an error */
int  fn_http_write(fn_unit_t *u, const uint8_t *p, size_t n);
/* READ in GET HEADERS mode: bytes given (0 none) */
size_t fn_http_read_header(fn_unit_t *u, uint8_t *out, size_t n);
/* CLOSE: 1 if it has to send the request first (PUT, POST or DELETE that
 * never went), then fn_http_closed says how it went */
int  fn_http_close_needs_send(const fn_unit_t *u);
/* -1 still going, else FN_OK or the error */
int  fn_http_result(const fn_unit_t *u);
int  fn_http_set_channel(fn_unit_t *u, int mode);
int  fn_http_channel(const fn_unit_t *u);
/* body bytes still to come from the server (0 when the body is all in) */
int  fn_http_more(const fn_unit_t *u);
/* kept-alive connections: closes old ones */
void fn_http_idle_poll(uint32_t now);
void fn_http_idle_close_all(void);

/* pw_fuji_json.c: the JSON channel mode on a unit */
/* CHANNEL MODE ($FC): 0 protocol, 1 JSON. FN_OK or why not. */
int  fn_json_mode(fn_unit_t *u, int mode);
void fn_json_free(fn_unit_t *u);
/* 1 once a PARSE has started: STATUS and READ are then the query's */
int  fn_json_on(const fn_unit_t *u);
/* PARSE: starts taking in the reply (FN_OK), or why it can't */
int  fn_json_parse_start(fn_unit_t *u, uint32_t now);
/* moves the reply into the document; checks it once it has all come */
void fn_json_poll(fn_unit_t *u);
/* -1 still taking it in, FN_OK parsed, else why not */
int  fn_json_parse_result(const fn_unit_t *u);
void fn_json_parse_timeout(fn_unit_t *u);
/* QUERY: the payload is the query. FN_OK (a value, perhaps empty) or why not. */
int  fn_json_query(fn_unit_t *u, const uint8_t *p, size_t n, int flags);
/* SET JSON PARAMETERS ($FB): 0 the query flags, 1 the line ending */
int  fn_json_param(fn_unit_t *u, int what, int value);
void fn_json_status(const fn_unit_t *u, uint16_t *waiting, uint8_t *connected, uint8_t *err);
size_t fn_json_read(fn_unit_t *u, uint8_t *out, size_t n);
/* the line ending new JSON units start with (FUJI RESET) */
void fn_json_set_eol(uint8_t eol);

#endif
