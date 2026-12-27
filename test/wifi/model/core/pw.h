/* Parrot Wi-Fi: the protocol engine's public API and the protocol's numbers.
 * See PROTOCOL.md. Portable C99, no OS or Pico headers. */
#ifndef PW_H
#define PW_H

#include <stdint.h>
#include <stddef.h>

#define PW_FW_VERSION    "0.5.0"
#define PW_BOARD         "pico2_w"
#define PW_PROTOCOL      2          /* the newest it speaks; an empty HELLO gets 1 */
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
/* protocol 2, the adapter's own (PROTOCOL.md "Setup", "Wi-Fi details"):
 * requests 0x09-0x0F and events 0xC3-0xC7 */
enum {
    PW_T_SETUP = 0x09, PW_T_SETUP_STOP = 0x0A, PW_T_BOOTSEL = 0x0B,
    PW_T_WIFI_INFO = 0x0C, PW_T_POWER_SAVE = 0x0D       /* 0.2.2 */
};
enum {
    PW_R_SETUP = 0x89, PW_R_SETUP_STOP = 0x8A, PW_R_BOOTSEL = 0x8B,
    PW_R_WIFI_INFO = 0x8C, PW_R_POWER_SAVE = 0x8D, PW_EV_SETUP = 0xC3
};
/* protocol 2, Transmit Files' page (PROTOCOL.md "Send", 0.3.0): requests
 * 0x20-0x24 and events 0xD0-0xD4 */
enum {
    PW_T_SEND_START = 0x20, PW_T_SEND_STOP = 0x21, PW_T_SEND_INFO = 0x22,
    PW_T_SEND_ANSWER = 0x23, PW_T_SEND_ACK = 0x24,
    PW_T_SEND_FILE = 0x25, PW_T_SEND_DATA = 0x26        /* 0.4.0 */
};
enum {
    PW_R_SEND_START = 0xA0, PW_R_SEND_STOP = 0xA1, PW_R_SEND_INFO = 0xA2,
    PW_EV_SEND = 0xD0, PW_EV_ASK = 0xD1, PW_EV_PART = 0xD2, PW_EV_PART_DATA = 0xD3, PW_EV_PART_END = 0xD4,
    PW_EV_SEND_TOOK = 0xD5                              /* 0.4.0 */
};
/* protocol 2, printing (PROTOCOL.md "Print", 0.5.0): requests 0x28-0x2E, events 0xD8 and 0xD9 */
enum {
    PW_T_PRINT_FIND = 0x28, PW_T_PRINT_OPEN = 0x29, PW_T_PRINT_JOB = 0x2A, PW_T_PRINT_DATA = 0x2B,
    PW_T_PRINT_END = 0x2C, PW_T_PRINT_STATUS = 0x2D, PW_T_PRINT_STOP = 0x2E
};
enum {
    PW_R_PRINT_FIND = 0xA8, PW_R_PRINT_OPEN = 0xA9, PW_R_PRINT_JOB = 0xAA, PW_R_PRINT_STATUS = 0xAD, PW_R_PRINT_STOP = 0xAE,
    PW_EV_PRINTER = 0xD8, PW_EV_PRINT_TOOK = 0xD9
};
/* their results */
enum {
    PW_PR_OK = 0, PW_PR_NO_RADIO = 1, PW_PR_NOT_ONLINE = 2, PW_PR_NOT_FOUND = 3, PW_PR_CONNECT = 4, PW_PR_TLS = 5,
    PW_PR_REFUSED = 6, PW_PR_TIMEOUT = 7, PW_PR_CUT = 8, PW_PR_NOT_AIRPRINT = 9, PW_PR_PASSWORD = 10, PW_PR_BUSY = 11,
    PW_PR_STOPPED = 12, PW_PR_MEMORY = 13
};
/* what a printer needs (bits) */
enum {
    PW_PN_PAPER = 1, PW_PN_JAM = 2, PW_PN_COVER = 4, PW_PN_INK = 8, PW_PN_PAUSED = 16, PW_PN_FULL = 32, PW_PN_OTHER = 64
};
#define PW_PRINT_WINDOW    4096u    /* a page's bytes on their way to the printer, at most */
/* SEND START's result */
enum { PW_SD_OK = 0, PW_SD_NO_RADIO = 1, PW_SD_NOT_ONLINE = 2, PW_SD_FAILED = 3 };
/* the page's phases (the SEND event) */
enum { PW_SP_OFF = 0, PW_SP_WAITING = 1, PW_SP_PAGE = 2, PW_SP_WRONG = 3, PW_SP_LOCKED = 4, PW_SP_IN = 5 };
#define PW_SEND_WINDOW     4096u    /* part bytes on their way to the cart, at most */
#define PW_SEND_INFO_MAX   12288u   /* the card's text (SEND INFO) */
#define PW_SEND_TEXT_MAX   1000u    /* an ask, or an answer */
#define PW_SEND_PART_MAX   262144u  /* a part of a file, either way */
#define PW_SEND_GONE       0xFFFFFFFFu  /* SEND TOOK: nobody wants the rest */
#define PW_SEND_TRIES      5        /* wrong codes before a new code */
#define PW_SEND_CODES      3        /* codes before it locks */
#define PW_SEND_SILENT_MS  20000u   /* nothing from the cart: the page closes */
/* HELLO's features (protocol 2): bits 0-7 the adapter's own, 8 and up FujiNet's */
#define PW_FEAT_SETUP     0x0001u   /* SETUP and SETUP_STOP */
#define PW_FEAT_BOOTSEL   0x0002u   /* BOOTSEL: restart in the USB bootloader */
#define PW_FEAT_NO_RADIO  0x0004u   /* no Wi-Fi chip answered: a Pico 2, not a Pico 2 W */
#define PW_FEAT_WIFI_INFO 0x0008u   /* WIFI_INFO: addresses, gateway, DNS, MAC, BSSID (0.2.2) */
#define PW_FEAT_POWER     0x0010u   /* POWER_SAVE: the radio's power save off and on (0.2.2) */
#define PW_FEAT_SEND      0x0020u   /* SEND: a page on the home network that hands files to the cart (0.3.0) */
#define PW_FEAT_SEND_GET  0x0040u   /* SEND FILE and SEND DATA: parts of files to a browser (0.4.0) */
#define PW_FEAT_PRINT     0x0080u   /* PRINT: AirPrint printers on the home network (0.5.0) */
/* bits 8 to 15 are FujiNet's */
#define PW_FEAT_FUJI      0x0100u   /* FUJI and FUJI RESET */
#define PW_FEAT_TNFS      0x0200u   /* TNFS GET and TNFS STAT */
#define PW_FEAT_TNFS_DIR  0x0400u   /* TNFS OPENDIR, READDIR and CLOSEDIR (0.2.2) */
#define PW_FEAT_JSON      0x0800u   /* the N: units' JSON channel mode: $FC 1, PARSE, QUERY (0.2.4) */
/* what this firmware has (NO_RADIO is added at run time) */
#define PW_FEATURES       (PW_FEAT_SETUP | PW_FEAT_BOOTSEL | PW_FEAT_WIFI_INFO | PW_FEAT_POWER | \
                           PW_FEAT_SEND | PW_FEAT_SEND_GET | PW_FEAT_PRINT | PW_FEAT_FUJI | PW_FEAT_TNFS | PW_FEAT_TNFS_DIR | PW_FEAT_JSON)
#define PW_BOOTSEL_MAGIC  "BOOTSEL!"    /* BOOTSEL's payload, all 8 bytes */
/* SETUP's result */
enum { PW_SU_OK = 0, PW_SU_NO_RADIO = 1, PW_SU_FAILED = 2 };
/* setup's phases (the SETUP event) */
enum {
    PW_PH_OFF = 0, PW_PH_WAITING = 1, PW_PH_PHONE = 2, PW_PH_PAGE = 3,
    PW_PH_JOINING = 4, PW_PH_ONLINE = 5, PW_PH_FAILED = 6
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
    PW_CUT = 10, PW_HOST = 11, PW_CANCELLED = 12, PW_MEMORY = 13,
    PW_TNFS = 14    /* protocol 2: the TNFS server said no (its error code is the status) */
};

/* timings, in milliseconds */
#define PW_JOIN_TIMEOUT_MS    30000u  /* a join gives up */
#define PW_RETRY_MS           30000u  /* OFFLINE tries the saved network again */
#define PW_SERVER_TIMEOUT_MS  30000u  /* the server sent nothing */
#define PW_HOST_TIMEOUT_MS    60000u  /* the host took nothing */
#define PW_FRAME_TIMEOUT_MS    2000u  /* a frame start that never completes */
#define PW_SCAN_TIMEOUT_MS    10000u  /* a scan that never ends */
#define PW_SETUP_LINGER_MS    10000u  /* setup's network stays this long once online */
#define PW_SETUP_MAX_MS       (15u * 60000u)  /* setup stops by itself */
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

/* The Mac model's pretend adapters (host/model.c): HELLO says this version,
 * with protocol1 it answers as 0.1.0 did (no features, no protocol 2
 * requests), and features keeps only those features (an older firmware:
 * the others' requests get ERROR unknown type). The Pico leaves them alone. */
extern const char *pw_opt_version;
extern int pw_opt_protocol1;
extern uint16_t pw_opt_features;
/* 1 if this adapter has the feature (PW_FEAT_*) */
int pw_has(uint16_t feature);

/* Names, for logs and the terminal. */
const char *pw_result_name(int result);
const char *pw_reason_name(int reason);
const char *pw_state_name(int state);

#endif
