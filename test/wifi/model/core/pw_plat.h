/* Parrot Wi-Fi: what the core needs from the platform (the Pico 2 W glue in
 * pico/, or the Mac model in host/). Everything is non-blocking: the core
 * polls. Only one TCP connection is used at a time. */
#ifndef PW_PLAT_H
#define PW_PLAT_H

#include <stdint.h>
#include <stddef.h>

/* ---- time and logging ---- */
uint32_t plat_ms(void);                 /* monotonic milliseconds (wraps) */

/* Milliseconds from t to now; 0 if t is later (read from the clock after
 * now, in the same pass). Wraps safely. */
static inline uint32_t pw_since(uint32_t now, uint32_t t)
{
    int32_t d = (int32_t)(now - t);
    return d > 0 ? (uint32_t)d : 0;
}
void plat_log(const char *line);        /* one line, no newline at the end */
/* One frame in (out = 0) or out (out = 1). The Pico can ignore it. */
void plat_log_frame(int out, uint8_t type, uint8_t tag, uint16_t len);
void plat_led(int on);                  /* called only when it changes */

/* ---- USB serial (CDC) ---- */
int plat_usb_read(uint8_t *buf, int max);       /* bytes read, 0 if none */
int plat_usb_room(void);                        /* bytes plat_usb_write takes now */
int plat_usb_write(const uint8_t *buf, int len);/* bytes taken */

/* ---- Wi-Fi ---- */
enum {
    PLAT_WIFI_DOWN,     /* not joined, not joining */
    PLAT_WIFI_JOINING,  /* joining */
    PLAT_WIFI_NOIP,     /* joined, waiting for DHCP */
    PLAT_WIFI_UP,       /* joined with an address */
    PLAT_WIFI_NONET,    /* failed: network not found */
    PLAT_WIFI_BADAUTH,  /* failed: password refused */
    PLAT_WIFI_FAIL      /* failed: other */
};
/* Start joining (an empty password means an open network). 0 = started. */
int  plat_wifi_join(const uint8_t *ssid, int ssid_len, const uint8_t *pw, int pw_len);
int  plat_wifi_status(uint8_t ip[4]);   /* PLAT_WIFI_*, ip filled when UP */
void plat_wifi_leave(void);
int  plat_wifi_rssi(void);              /* dBm of the joined network */
/* Start a scan, 0 = started. Results go to pw_scan_result(). */
int  plat_wifi_scan_start(void);
int  plat_wifi_scan_busy(void);         /* 1 while the scan runs */

/* ---- the saved network: one record of PW_CREDS_REC bytes (pw_creds.h) ---- */
int plat_creds_load(uint8_t *rec, int len);       /* 0 = read (may be blank) */
int plat_creds_save(const uint8_t *rec, int len); /* 0 = saved */
int plat_creds_erase(void);                       /* 0 = erased */

/* ---- TCP ---- */
enum {
    PLAT_TCP_RESOLVING,     /* looking up the name */
    PLAT_TCP_CONNECTING,
    PLAT_TCP_OPEN,
    PLAT_TCP_DNS_FAILED,
    PLAT_TCP_FAILED         /* couldn't connect */
};
#define PLAT_EOF (-1)   /* the server closed its side */
#define PLAT_ERR (-2)   /* the connection broke */
/* Look up the host and connect, without blocking. A connection id >= 0,
 * or -1 if there is no memory for one. */
int  plat_tcp_open(const char *host, uint16_t port);
int  plat_tcp_state(int id, int32_t *detail);
/* Received bytes stay with the platform until read here, and the TCP
 * window opens only as they are read: reading is the flow control.
 * Returns bytes read (> 0), 0 if none yet, PLAT_EOF or PLAT_ERR. */
int  plat_tcp_read(int id, uint8_t *buf, int max);
/* Bytes taken (0 if no room now) or PLAT_ERR. */
int  plat_tcp_write(int id, const uint8_t *buf, int len);
void plat_tcp_close(int id);

/* Mac model only: fetch a URL from somewhere else. Write the URL to use
 * into out and return 1, or return 0 to fetch it as it is. */
int  plat_map_url(const char *url, char *out, int outsz);

#endif
