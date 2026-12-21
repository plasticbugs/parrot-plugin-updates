/* A read-only TNFS client over UDP: STAT a file, and read one in order,
 * as the host takes it. Written from the TNFS protocol document (the
 * spectranet tnfs-protocol.md). Its states and results are the GET's
 * (pw_fetch.h), so the engine streams it like a GET. */
#ifndef PW_TNFS_H
#define PW_TNFS_H

#include <stdint.h>
#include <stddef.h>
#include "pw_url.h"
#include "pw_fetch.h"

#define PW_TNFS_PORT     16384
#define PW_TNFS_PATH_MAX 255
#define PW_TNFS_BLOCK    512        /* bytes asked for in one READ */

typedef struct {
    /* the same names as pw_fetch_t's, for the engine */
    int state;                  /* PW_F_* */
    int result;                 /* PW_OK, or why it stopped (PW_TNFS: status says which) */
    int32_t detail;
    int status;                 /* 200 when the file is open, else the TNFS error code */
    uint8_t redirects;          /* always 0 */
    int64_t length;             /* the size STAT gave, -1 until then */
    uint64_t body;              /* bytes handed out */

    /* what STAT said */
    uint16_t mode;
    uint32_t size, mtime, ctime;

    /* inside */
    uint8_t step;
    uint8_t want_body;
    int udp;
    char host[PW_HOST_MAX + 1];
    uint16_t port;
    char path[PW_TNFS_PATH_MAX + 1];
    uint8_t sid[2];
    uint8_t seq, fd, mounted, opened, eof;
    uint8_t pkt[PW_TNFS_PATH_MAX + 16];     /* the request waiting for its answer */
    uint16_t pkt_len;
    uint8_t in_flight;
    uint8_t tries;
    uint16_t retry_ms;          /* the server's minimum retry time, clamped */
    uint16_t wait_ms;           /* before the next try */
    uint32_t t_sent, t_start;
    uint8_t data[PW_TNFS_BLOCK];
    uint16_t data_off, data_len;
} pw_tnfs_t;

/* tnfs://host[:port]/path. With want_body, it opens the file after STAT
 * and state reaches PW_F_BODY; without, it stops (PW_F_DONE) after STAT. */
void pw_tnfs_start(pw_tnfs_t *t, const char *url, size_t n, int want_body, uint32_t now);
int  pw_tnfs_poll(pw_tnfs_t *t, uint32_t now);
/* In PW_F_BODY: up to max bytes, > 0, 0 none yet, -1 finished (state is
 * PW_F_DONE, result PW_OK when the whole file, as long as STAT said, came). */
int  pw_tnfs_read(pw_tnfs_t *t, uint8_t *out, size_t max, uint32_t now);
/* Closes the file and the session (without waiting for answers). */
void pw_tnfs_stop(pw_tnfs_t *t);

#endif
