// reg.h -- registry.json and firmware.json from the plugins site, and the
// card's plugins held up against them as the site's Update page does it
// (site/assets/card.js compare()).
// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "card.h"
#include "json.h"

#define REG_MAX   128
#define POOL_SIZE 20480                 // the entries' URLs and what's new

typedef struct {
    char id[33], name[33], version[17];
    char file[16];                      // download.name (8.3)
    uint16_t url, from, news;           // in the pool: download.url, download.from, what's new
    uint32_t size;                      // download.size
    uint8_t sha256[32];                 // download.sha256
    uint8_t image_sha256[32];
    bool has_image;
    uint8_t folder;                     // reg_folders[]: where a new one goes (0: /PLUGINS)
    uint8_t tags[4], ntags;             // its first tags (reg.c's own list of them)
    bool ok;                            // every field it needs, well formed
} reg_plugin_t;

// Where a new plugin goes on the card: the folder of the first of its tags
// that has one, else /PLUGINS. registry.json's card_folders ({tag: folder},
// the site's registry.config.json) says which tags have folders; a registry
// without it gets the table built in here (arcade, consoles, computers). An
// update stays where the old plugin is.
#define REG_FOLDERS 8
#define REG_FOLDER_LEN 48
extern char reg_folders[REG_FOLDERS][REG_FOLDER_LEN];    // [0] is "/PLUGINS"
extern int reg_nfolders;

extern reg_plugin_t reg_plugins[REG_MAX];
extern int reg_n;
extern bool reg_more;                   // more than REG_MAX entries (the rest left out)
const char *reg_str(uint16_t at);       // a string in the pool

// registry.json, as it comes: reg_start(), reg_feed() with each piece, reg_end()
void reg_start(void);
bool reg_feed(const uint8_t *data, uint32_t n);
bool reg_end(void);                     // true: a registry (format 1) with its plugins read

typedef struct {
    bool ok;
    char version[17];
    uint32_t size;
    uint8_t sha256[32];
    char url[256];
} firmware_t;
extern firmware_t reg_fw;
void fw_start(void);
bool fw_feed(const uint8_t *data, uint32_t n);
bool fw_end(void);

// ---- the lists, as the Update page has them --------------------------------------------
enum {
    L_FIRMWARE,                         // the firmware line
    L_UPDATE,                           // updates: ticked to start with
    L_FRESH,                            // more plugins: not on the card yet
    L_TWICE,                            // on the card more than once: left alone
    L_NEWER,                            // newer than the site's
    L_UNKNOWN,                          // not on the site (test builds, other places)
    L_BAD,                              // .CVP files the cart can't read
    L_CURRENT,                          // up to date
};

typedef struct {
    uint8_t list;                       // L_*
    int16_t card;                       // card_plugins[], or -1
    int16_t reg;                        // reg_plugins[], or -1
    int16_t card2;                      // L_TWICE: the next copy
    bool released;                      // L_CURRENT: the site's own build
    bool clash;                         // L_FRESH: its file name is taken
    bool ticked;
    uint8_t state;                      // ST_*
    char said[28];                      // how it's going ("Writing 50%", "Updated to 0.1.10")
    const char *why;                    // ST_FAILED: why, in words
} item_t;

enum { ST_NONE, ST_WAITING, ST_DOWNLOADING, ST_CHECKING, ST_WRITING, ST_DONE, ST_FAILED };

#define ITEMS_MAX (REG_MAX + CARD_MAX + 1)
extern item_t items[ITEMS_MAX];
extern int nitems;

// fw_state: what the firmware line says
enum { FW_NONE, FW_NEWEST, FW_OLD, FW_OLDER_THAN_121, FW_UNKNOWN };
extern int fw_state;

void reg_compare(void);
// the item's name and the line under it
const char *item_name(const item_t *it);
