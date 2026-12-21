/* TNFS folder listings for the host (protocol 2, Parrot Wi-Fi 0.2.2):
 * TNFS OPENDIR, READDIR and CLOSEDIR. See PROTOCOL.md, "TNFS folders".
 * Written from the TNFS protocol document (tnfs-protocol.md), not from
 * any TNFS server's or client's code. */
#ifndef PW_TNFSDIR_H
#define PW_TNFSDIR_H

#include <stdint.h>
#include <stddef.h>

/* an entry's flags, as the host gets them */
#define PW_DIR_FOLDER   0x01    /* a folder */
#define PW_DIR_UNKNOWN  0x02    /* the adapter couldn't tell (its STAT failed): size and time 0 */

/* the OPENDIR reply's flags */
#define PW_DIR_EXTENDED 0x01    /* the server has OPENDIRX: sorted, folders first */

#define PW_DIR_ROOM_MIN 273     /* READDIR's room: at least one entry of the longest name */
#define PW_DIR_WAIT_MS  500     /* READDIR answers with what it has after this */

/* Handles request types PW_T_TNFS_OPENDIR to PW_T_TNFS_CLOSEDIR. */
void pw_tnfsdir_request(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t n);
void pw_tnfsdir_poll(uint32_t now);
/* Closes the listing (the host went away). */
void pw_tnfsdir_reset(void);
/* The terminal's dir: lists the folder in lines of text. */
void pw_tnfsdir_text(const char *url, size_t n);
/* 1 while the terminal's dir runs; Ctrl-C stops it. */
int  pw_tnfsdir_text_running(void);
void pw_tnfsdir_text_stop(void);

#endif
