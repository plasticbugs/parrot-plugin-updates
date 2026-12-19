/* Parrot Wi-Fi: the protocol engine's public API and the protocol's numbers.
 * See PROTOCOL.md. Portable C99, no OS or Pico headers. */
#ifndef PW_H
#define PW_H

#include <stdint.h>
#include <stddef.h>

#define PW_FW_VERSION    "0.1.0"
#define PW_BOARD         "pico2_w"
#define PW_PROTOCOL      1
#define PW_MAX_PAYLOAD   1024
#define PW_USER_AGENT    "ParrotWiFi/" PW_FW_VERSION

/* requests (host -> adapter) */
enum {
    PW_T_HELLO = 0x01, PW_T_STATUS = 0x02, PW_T_SCAN = 0x03, PW_T_JOIN = 0x04,
    PW_T_FORGET = 0x05, PW_T_GET = 0x06, PW_T_ACK = 0x07, PW_T_CANCEL = 0x08
};
/* what the adapter sends */
enum {
    PW_R_HELLO = 0x81, PW_R_STATUS = 0x82, PW_R_SCAN = 0x83, PW_R_JOIN = 0x84,
    PW_R_FORGET = 0x85, PW_R_HEAD = 0x86, PW_R_DATA = 0x87, PW_R_END = 0x88,
    PW_EV_STATUS = 0xC2, PW_R_ERROR = 0xFF
};
/* ERROR codes */
enum { PW_ERR_UNKNOWN = 1, PW_ERR_PAYLOAD = 2, PW_ERR_BUSY = 3 };

/* Wi-Fi states and reasons */
enum { PW_ST_NONE = 0, PW_ST_JOINING = 1, PW_ST_ONLINE = 2, PW_ST_OFFLINE = 3 };
enum {
    PW_RS_OK = 0, PW_RS_NOT_FOUND = 1, PW_RS_PASSWORD = 2, PW_RS_NO_ADDRESS = 3,
    PW_RS_TIMEOUT = 4, PW_RS_LOST = 5, PW_RS_CHIP = 6, PW_RS_BAD_REQUEST = 7
};

/* GET results (END) */
enum {
    PW_OK = 0, PW_NO_WIFI = 1, PW_BAD_URL = 2, PW_DNS = 3, PW_CONNECT = 4,
    PW_TLS = 5, PW_CERT = 6, PW_HTTP = 7, PW_REDIRECT = 8, PW_TIMEOUT = 9,
    PW_CUT = 10, PW_HOST = 11, PW_CANCELLED = 12, PW_MEMORY = 13
};

/* timings, in milliseconds */
#define PW_JOIN_TIMEOUT_MS    30000u  /* a join gives up */
#define PW_RETRY_MS           30000u  /* OFFLINE tries the saved network again */
#define PW_SERVER_TIMEOUT_MS  30000u  /* the server sent nothing */
#define PW_HOST_TIMEOUT_MS    60000u  /* the host took nothing */
#define PW_FRAME_TIMEOUT_MS    2000u  /* a frame start that never completes */
#define PW_SCAN_TIMEOUT_MS    10000u  /* a scan that never ends */
#define PW_MAX_REDIRECTS      5
#define PW_SCAN_MAX           24

/* The adapter is plugged in (power on, or a new client in the Mac model):
 * a fresh start. Loads the saved network and starts joining it. */
void pw_start(void);
/* Call as often as possible from the main loop. */
void pw_poll(void);
/* The host went away (USB reset or remount, port closed): any GET stops,
 * input and queued output are dropped. The Wi-Fi state stays. */
void pw_host_reset(void);
/* Unplugged (Mac model): stop everything, close connections. */
void pw_stop(void);

/* The platform reports each network a scan finds (any order, repeats ok). */
void pw_scan_result(const uint8_t *ssid, int ssid_len, int rssi, int channel, int secure);

/* Body bytes queued in DATA frames since the program started (never reset). */
uint64_t pw_data_sent_total(void);

/* Names, for logs and the terminal. */
const char *pw_result_name(int result);
const char *pw_reason_name(int reason);
const char *pw_state_name(int state);

#endif
