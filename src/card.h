// card.h -- the SD card for Online Updater: the plugins on it, read as the cart's
// menu and the plugins site's Update page read them, and the safe way a
// plugin is put in place.
//
// Putting a plugin in place. The file system can make, delete and rename a
// file, but a rename cut short by the power loses the file's name, so the
// last copy of a plugin is never renamed. For a plugin T (SMS.CVP) in its
// folder:
//
//   T.PART    the download (cvnet_get_file: its size and SHA-256 checked
//             against the registry, and read back from the card)
//   T.OK      a mark that T.PART is good: its SHA-256 and size
//   N-NEW.CVP T.PART renamed, when T is there (the old plugin): a whole,
//             good copy of the new plugin that the menu can run
//   T         the old one deleted, the new one copied from N-NEW.CVP (the
//             first sector last), and read back against the mark
//   and then N-NEW.CVP and T.OK deleted.
//
// At every moment the card holds a plugin the menu can run: the old T until
// N-NEW.CVP is there, N-NEW.CVP until the new T has been read back. A cut
// leaves T.OK, and the app finishes the job when it starts next
// (card_recover). A new plugin, with no T yet, is T.PART renamed to T.
// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cvsd.h"

#define CARD_MAX     128                // .CVP files we look at
#define DIRS_MAX     48                 // folders under /PLUGINS
#define DIR_LEN      96
#define FILE_LEN     64
#define DEPTH_MAX    8                  // folders below /PLUGINS, as the Update page goes

enum { CVP_OK = 0, CVP_EMAGIC = -1, CVP_ESIZE = -2, CVP_EID = -3 };

typedef struct {
    int8_t code;                        // CVP_*
    uint8_t sha256[32];                 // the image's
    char id[33], name[33], version[17];
} cvp_t;

typedef struct {
    uint8_t dir;                        // card_dirs[]
    char file[FILE_LEN];
    uint32_t size;
    cvp_t h;
} card_plugin_t;

extern fs_t card_fs;                    // the card, with writes
extern char card_dirs[DIRS_MAX][DIR_LEN];
extern int card_ndirs;
extern card_plugin_t card_plugins[CARD_MAX];
extern int card_n;
extern bool card_more;                  // there were more .CVP files than CARD_MAX
extern char card_firmware[17];          // CART.TXT's firmware ("" with no CART.TXT)

// the card started and mounted: NULL, or why not (words for the screen)
const char *card_mount(void);

// a .CVP's header (its first 512 bytes, the file's size), as card.js parse()
void cvp_parse(const uint8_t *b, uint32_t size, cvp_t *h);
// tools/cvp.py vercmp(): the first three numbers
int vercmp(const char *a, const char *b);

// Reading the card's plugins, a few files a call: true when done.
void card_scan_start(void);
bool card_scan_step(void);

// "PLUGINS/ARCADE/DKONG.CVP" for the screen
void card_path(const card_plugin_t *p, char *out, int max);

// ---- files ---------------------------------------------------------------------------
bool card_exists(const char *dir, const char *name, uint32_t *size);
int card_delete(const char *dir, const char *name);      // FS_OK, or FS_ENOFILE if it wasn't there
int card_rename(const char *dir, const char *from, const char *to);
int card_mkdirs(const char *path);                       // "/PLUGINS/ARCADE", each level found or made
// a file's first 512 bytes, and its size
bool card_head(const char *dir, const char *name, uint8_t out[512], uint32_t *size);
// A file opened to read any sector of it (the Wi-Fi firmware at the end of
// UPDATES.CVP), with the copy's second open file: not while a job runs.
bool card_ro_open(const char *dir, const char *name, uint32_t *size);
bool card_ro_read(uint32_t sector, uint8_t out[512]);

// ---- the job: checking, copying, putting a plugin in place ---------------------------
// One job at a time, run a few sectors a call by card_job_step(): CARD_BUSY
// until it ends, then 0 or a CARD_E_*.
enum {
    CARD_DONE = 0, CARD_BUSY = 1,
    CARD_E_IO = -1,                     // the card couldn't be read or written
    CARD_E_FULL = -2,
    CARD_E_MATCH = -3,                  // a file isn't what its mark says
    CARD_E_GONE = -4,                   // nothing to put in place (the download was lost)
};

// Put the plugin `name` in place in dir from name.PART (see the top), or
// finish that after a cut. part_good: the .PART was checked just now.
// With no mark (name.OK), it cleans up what's left and ends with CARD_E_GONE.
void card_place_start(const char *dir, const char *name, bool part_good);
// Write the mark for dir/name.PART: its size and SHA-256.
int card_mark(const char *dir, const char *name, uint32_t size, const uint8_t sha256[32]);
int card_job_step(void);
// what the job did, for the screen ("Updated", "Added"), once it has ended
const char *card_job_what(void);
// the job's progress, 0..100
int card_job_percent(void);

// At the start: every mark in the plugin folders (a job cut off) and
// every .PART left (a download cut off), in a list to finish: how many.
int card_leftovers(void);
// the k'th: its folder and plugin name
bool card_leftover(int k, const char **dir, const char **name);
