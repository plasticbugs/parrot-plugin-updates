/* FujiNet's network device (N:) inside the adapter: the FUJI request
 * (protocol 2) and its numbers. See PROTOCOL.md, "FujiNet". Written from
 * FujiNet's public documentation and observed behaviour, not its code. */
#ifndef PW_FUJI_H
#define PW_FUJI_H

#include <stdint.h>
#include <stddef.h>

/* requests (host -> adapter) and what the adapter sends back */
enum {
    PW_T_FUJI = 0x10, PW_T_FUJI_RESET = 0x11, PW_T_TNFS_GET = 0x12, PW_T_TNFS_STAT = 0x13,
    PW_T_TNFS_OPENDIR = 0x14, PW_T_TNFS_READDIR = 0x15, PW_T_TNFS_CLOSEDIR = 0x16   /* 0.2.2 */
};
enum {
    PW_R_FUJI = 0x90, PW_R_FUJI_RESET = 0x91, PW_R_TNFS_STAT = 0x93,
    PW_R_TNFS_OPENDIR = 0x94, PW_R_TNFS_READDIR = 0x95, PW_R_TNFS_CLOSEDIR = 0x96,
    PW_EV_FUJI = 0xC8           /* data waiting on a unit (when asked for) */
};

/* HELLO's features: bits 8 to 15 are FujiNet's */
/* HELLO's FujiNet feature bits (PW_FEAT_FUJI, PW_FEAT_TNFS, PW_FEAT_TNFS_DIR,
 * PW_FEAT_JSON) are in pw.h */

/* FujiNet's answers and status codes */
#define FN_ACK 0x06
#define FN_NAK 0x15
enum {
    FN_OK = 1,
    FN_WRITE_ONLY = 131,        /* the channel is write-only now */
    FN_INVALID_CMD = 132,
    FN_NO_PROTOCOL = 133,       /* the unit isn't open */
    FN_READ_ONLY = 135,
    FN_EOF = 136,               /* end of file, or the server closed */
    FN_TIMEOUT = 138,
    FN_GENERAL = 144,
    FN_NOT_IMPL = 146,          /* a command or scheme the adapter hasn't got */
    FN_BAD_SPEC = 165,          /* the device spec (URL) can't be used */
    FN_DENIED = 167,
    FN_NOT_FOUND = 170,         /* HTTP 404 and 410, or a host name that doesn't resolve */
    FN_REFUSED = 200,
    FN_UNREACHABLE = 201,
    FN_CONN_TIMEOUT = 202,
    FN_NET_DOWN = 203,          /* no Wi-Fi */
    FN_RESET = 204,             /* the connection broke */
    FN_NOT_CONNECTED = 207,
    FN_BAD_LOGIN = 212,
    FN_JSON_BAD = 213,          /* PARSE: the reply isn't JSON */
    FN_HTTP_4XX = 214,
    FN_HTTP_5XX = 215,
    FN_NO_MEMORY = 255
};

/* the unit commands the adapter knows */
enum {
    FN_C_OPEN = 0x4F, FN_C_CLOSE = 0x43, FN_C_READ = 0x52, FN_C_WRITE = 0x57,
    FN_C_STATUS = 0x53, FN_C_CHANNEL = 0x4D, FN_C_UDP_DEST = 0x44,
    FN_C_TRANSLATION = 0x54, FN_C_PROTO_MODE = 0xFC,
    FN_C_PARSE = 0x50, FN_C_QUERY = 0x51, FN_C_JSON_PARAM = 0xFB    /* JSON (0.2.4) */
};

#define FN_UNIT_FIRST 0x71      /* N1 */
#define FN_UNITS      8         /* N1 to N8 */
#define FN_MAX_PARAMS 8
#define FN_MAX_REPLY  (1024 - 2)    /* data bytes in one FUJI reply */

/* engine.c calls these */
void pw_fuji_init(void);
/* Closes every unit (host gone, adapter unplugged, FUJI RESET). */
void pw_fuji_reset(void);
/* Handles request types 0x10 to 0x1F; 0 if the type isn't one it knows. */
int  pw_fuji_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n);
void pw_fuji_poll(uint32_t now);

#endif
