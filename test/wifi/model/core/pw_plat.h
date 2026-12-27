/* Parrot Wi-Fi: what the core needs from the platform (the Pico 2 W glue in
 * pico/, or the Mac model in host/). Everything is non-blocking: the core
 * polls. Several TCP connections and UDP sockets can be open at once (the
 * GET, the FujiNet units, TNFS): up to PLAT_TCP_MAX and PLAT_UDP_MAX. */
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
/* The network's details (WIFI_INFO). mac is the radio's own, known with no
 * network too (zeros with no radio); the rest only when online is 1 (the
 * caller has seen PLAT_WIFI_UP), else zeros. DNS servers the network gave
 * (DHCP), dns2 zeros if there is one only. An ioctl on the Pico (the
 * BSSID): not on every loop. */
typedef struct {
    uint8_t mac[6];
    uint8_t netmask[4], gateway[4], dns[4], dns2[4];
    uint8_t bssid[6];
} plat_wifi_info_t;
void plat_wifi_info(plat_wifi_info_t *i, int online);
/* The radio's power save: 1 its default (the Pico's PM2), 0 off (no power
 * save: lower and steadier latency, more current). 0 = done. */
int  plat_wifi_power_save(int on);
/* Start a scan, 0 = started. Results go to pw_scan_result(). */
int  plat_wifi_scan_start(void);
int  plat_wifi_scan_busy(void);         /* 1 while the scan runs */

/* ---- the saved network: one record of PW_CREDS_REC bytes (pw_creds.h) ---- */
int plat_creds_load(uint8_t *rec, int len);       /* 0 = read (may be blank) */
int plat_creds_save(const uint8_t *rec, int len); /* 0 = saved */
int plat_creds_erase(void);                       /* 0 = erased */

/* ---- TCP ---- */
#define PLAT_TCP_MAX 12     /* the GET, 8 units, kept-alive connections */
#define PLAT_UDP_MAX 11     /* 8 units, a TNFS GET, a TNFS STAT and a TNFS listing */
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
 * or -1 if there is no memory for one. Nagle is off. */
int  plat_tcp_open(const char *host, uint16_t port);
int  plat_tcp_state(int id, int32_t *detail);
/* Received bytes stay with the platform until read here, and the TCP
 * window opens only as they are read: reading is the flow control.
 * Returns bytes read (> 0), 0 if none yet, PLAT_EOF or PLAT_ERR. */
int  plat_tcp_read(int id, uint8_t *buf, int max);
/* Bytes taken (0 if no room now) or PLAT_ERR. */
int  plat_tcp_write(int id, const uint8_t *buf, int len);
void plat_tcp_close(int id);

/* ---- protocol 2: setup mode, the bootloader, the radio ----
 * Setup mode is the adapter's own Wi-Fi network for a phone (the Pico 2 W
 * is an access point, with DHCP and a DNS that answers every name with
 * itself) and a small web server on port 80 there. The Mac model's
 * network is pretend: its web server listens on 127.0.0.1. */
int  plat_radio_missing(void);          /* 1: no Wi-Fi chip answered at the start */
/* Start the network (WPA2 with this password) and its web server. 0 = up. */
int  plat_ap_start(const char *ssid, const char *password);
void plat_ap_stop(void);
int  plat_ap_clients(void);             /* phones joined now (an ioctl: not every loop) */
const char *plat_ap_host(void);         /* the web server's address as a browser has it: "192.168.4.1" */
/* The web server's connections (setup's page, or Transmit Files' below: never
 * both), PLAT_AP_CONNS or PLAT_SRV_MAX of them at most: a new one's id
 * (from 0), or -1. Read and write as for TCP above; close sends what was
 * written first. */
#define PLAT_AP_CONNS 4
#define PLAT_SRV_MAX 6
int  plat_srv_accept(void);
int  plat_srv_read(int id, uint8_t *buf, int max);
int  plat_srv_write(int id, const uint8_t *buf, int len);
void plat_srv_close(int id);
void plat_random(uint8_t *buf, int n);  /* for setup's password */
void plat_board_id(uint8_t id[8]);      /* for setup's network name */
/* Restart in the USB bootloader (the Mac model: hang up, as a replug). */
void plat_bootsel(void);

/* ---- Transmit Files (0.3.0, PROTOCOL.md "Send") ----
 * The same small web server on the home network instead: port 80 of the
 * station's address. It listens only between start and stop. */
int  plat_web_start(void);              /* 0 = listening */
void plat_web_stop(void);
/* The address a browser uses: "192.168.1.23" (the Mac model: 127.0.0.1 and
 * its port), for the IP the engine has. */
void plat_web_host(const uint8_t ip[4], char *out, int max);
/* mDNS's multicast socket (224.0.0.251, port 5353). open: 0 = joined. send:
 * to the group, or to one address when to isn't NULL. recv: a datagram's
 * length, 0 if none. */
int  plat_mcast_open(void);
int  plat_mcast_send(const uint8_t *buf, int len, const uint8_t to[4], uint16_t port);
int  plat_mcast_recv(uint8_t *buf, int max, uint8_t from[4], uint16_t *port);
void plat_mcast_close(void);

/* ---- UDP ---- */
/* A UDP socket on local port lport (0, or lport taken: any free port).
 * With a host, it looks the host up and sends to host:port; without
 * (NULL), it has no destination until plat_udp_dest(). An id >= 0, or -1
 * if there is no memory for one. */
int  plat_udp_open(const char *host, uint16_t port, uint16_t lport);
/* PLAT_TCP_RESOLVING while the destination is looked up, PLAT_TCP_OPEN
 * when it can send (or has no destination), PLAT_TCP_DNS_FAILED or
 * PLAT_TCP_FAILED. */
int  plat_udp_state(int id, int32_t *detail);
/* A new destination: a name to look up, or (host NULL) the address ip. */
void plat_udp_dest(int id, const char *host, const uint8_t ip[4], uint16_t port);
/* Sends one datagram to the destination: len, 0 if it can't now (no
 * destination yet, no memory), PLAT_ERR if it never will. */
int  plat_udp_send(int id, const uint8_t *buf, int len);
/* The next datagram received: its length (bytes past max are lost), 0 if
 * none; ip and port (may be NULL) get the sender. */
int  plat_udp_recv(int id, uint8_t *buf, int max, uint8_t ip[4], uint16_t *port);
void plat_udp_close(int id);

/* ---- the terminal's "net" (0.2.3) ---- */
/* The chip and its revision ("RP2350 A2"), for the terminal's version. */
const char *plat_chip(void);
/* What the network stack holds now, a line at a time through out (no
 * newline): the interfaces and the default route, the TCP and UDP slots
 * in use, lwIP's connections by state and its free buffers. For finding a
 * wrong route or a leak on a real Pico. */
void plat_net_text(void (*out)(const char *line));

/* Mac model only: fetch a URL from somewhere else. Write the URL to use
 * into out and return 1, or return 0 to fetch it as it is. */
int  plat_map_url(const char *url, char *out, int outsz);

#endif
