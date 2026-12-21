// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// Online Updater: the plugins on the SD card brought up to date over Wi-Fi, with a
// Parrot Wi-Fi adapter (a Raspberry Pi Pico 2 W running PARROTWIFI.UF2) on
// the cart's USB hub. It reads the card's plugins, gets the plugins site's
// registry.json and firmware.json, and lists them as the site's Update page
// does (site/assets/card.js); you tick what to install. Each download goes
// into a file of its own and is checked against the registry's size and
// SHA-256 before it takes the old plugin's place (card.h has how, so a
// pulled cable or the power going off never loses a plugin). When CART.TXT
// says the cart's firmware is older than the site's, it offers
// PARROTCART.UF2 for the card's root, for the menu to install.
//
// The Wi-Fi screen lists the networks in range. The password is typed on an
// on-screen keyboard, or on a USB keyboard on the hub. The adapter keeps
// the network in its own flash, never on the card.
//
// Made with the kit's tools/new-plugin.py, and the SDK's NET (cvnet.h).
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "cvfont.h"
#include "cvinput.h"
#include "cvkernel.h"
#include "cvnet.h"
#include "cvscreen.h"
#include "cvsd.h"
#include "cvusb.h"
#include "handoff.h"
#include "rom_image.h"

#include "card.h"
#include "reg.h"

#define NAME "Online Updater"
#ifndef SITE                            // (the tests point it at a copy of the site)
#define SITE "https://plasticbugs.github.io/parrot-cart-plugins/"
#endif
#define REG_URL SITE "registry.json"
#define FW_URL  SITE "firmware.json"
#define SELF_ID "parrotcart.updates"

// ---- the screen: 24 rows of 40 characters (cvfont.h) ----------------------------------------
#define ROWS 24
#define COLS 40
static char text[ROWS][COLS + 1];
static uint8_t ink[ROWS], paper[ROWS];
static int8_t hi_from[ROWS], hi_to[ROWS];       // a part in the other colour of the row's pair (a cursor)

static void __attribute__((format(printf, 4, 5))) say(int row, uint8_t fg, uint8_t bg, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text[row], sizeof text[row], fmt, ap);
    va_end(ap);
    ink[row] = fg;
    paper[row] = bg;
    hi_from[row] = hi_to[row] = -1;
}

static void blank(int from, int to) {
    for (int r = from; r <= to; r++) say(r, C_WHITE, C_BLACK, "%s", "");
}

// s on two rows, cut at a space
static void wrap2(int row, uint8_t fg, const char *s) {
    char a[COLS + 1] = "", b[COLS + 1] = "";
    const int n = (int)strlen(s);
    if (n <= COLS) {
        snprintf(a, sizeof a, "%s", s);
    } else {
        int cut = COLS;
        while (cut > 0 && s[cut] != ' ') cut--;
        if (!cut) cut = COLS;
        snprintf(a, sizeof a, "%.*s", cut, s);
        snprintf(b, sizeof b, "%s", s + cut + (s[cut] == ' '));
    }
    say(row, fg, C_BLACK, "%s", a);
    say(row + 1, fg, C_BLACK, "%s", b);
}

// ---- input: the controller, and a USB keyboard ----------------------------------------------
enum { EV_UP, EV_DOWN, EV_LEFT, EV_RIGHT, EV_FIRE, EV_KEY, EV_CHAR, EV_BACK, EV_ENTER, EV_ESC };
typedef struct {
    int kind;
    int key;                            // EV_KEY: 0-9, CVIN_STAR, CVIN_HASH; EV_CHAR: the character
} ev_t;

static cvin_t in;
#define EVQ 16
static ev_t evq[EVQ];
static int evq_n;
#define DIRS (CVIN_UP | CVIN_DOWN | CVIN_LEFT | CVIN_RIGHT)
static uint8_t held_dir;
static uint32_t held_next;

static void push(int kind, int key) {
    if (evq_n < EVQ) evq[evq_n++] = (ev_t){kind, key};
}

static void push_dir(uint8_t d) {
    if (d & CVIN_UP) push(EV_UP, 0);
    if (d & CVIN_DOWN) push(EV_DOWN, 0);
    if (d & CVIN_LEFT) push(EV_LEFT, 0);
    if (d & CVIN_RIGHT) push(EV_RIGHT, 0);
}

static void input_step(uint32_t t) {
    cvin_update(&in);
    const uint8_t pressed = cvin_pressed(&in);
    const int key = cvin_key(&in);
    const uint8_t dirs = in.held & DIRS;
    if (pressed & DIRS) {               // a direction: once, and again 10 times a second after 0.4 s held
        push_dir(pressed & DIRS);
        held_dir = pressed & DIRS;
        held_next = t + 400000;
    } else if (dirs && dirs == held_dir && (int32_t)(t - held_next) >= 0) {
        push_dir(held_dir);
        held_next = t + 100000;
    } else if (dirs != held_dir) {
        held_dir = 0;
    }
    if (pressed & (CVIN_FIRE_L | CVIN_FIRE_R)) push(EV_FIRE, 0);
    if (key >= 0) push(EV_KEY, key);
}

static void key_in(const cvkey_t *k) {
    if (!k->down) return;
    switch (k->usage) {
    case 0x52: push(EV_UP, 0); return;
    case 0x51: push(EV_DOWN, 0); return;
    case 0x50: push(EV_LEFT, 0); return;
    case 0x4F: push(EV_RIGHT, 0); return;
    case 0x28: case 0x58: push(EV_ENTER, 0); return;
    case 0x29: push(EV_ESC, 0); return;
    case 0x2A: push(EV_BACK, 0); return;
    }
    if (k->ascii >= 32 && k->ascii < 127) push(EV_CHAR, k->ascii);
}

// ---- the adapter ------------------------------------------------------------------------------
static cvnet_wifi_t wifi;

static const char *bars(int rssi) {
    return rssi >= -55 ? "****" : rssi >= -65 ? "*** " : rssi >= -75 ? "**  " : "*   ";
}

// the top row's right end
static const char *wifi_short(void) {
    static char s[40];
    if (!cvnet_adapter()) return "No adapter";
    switch (wifi.state) {
    case CVNET_WIFI_ONLINE: snprintf(s, sizeof s, "%.20s %s", wifi.ssid, bars(wifi.rssi)); return s;
    case CVNET_WIFI_JOINING: return "Joining...";
    case CVNET_WIFI_OFFLINE: return "Offline";
    default: return "No Wi-Fi yet";
    }
}

// the Wi-Fi in a sentence
static const char *wifi_long(void) {
    static char s[120];
    if (!cvnet_adapter()) return "No Wi-Fi adapter. Plug it into the USB hub.";
    switch (wifi.state) {
    case CVNET_WIFI_ONLINE: snprintf(s, sizeof s, "Online through %s.", wifi.ssid); return s;
    case CVNET_WIFI_JOINING: snprintf(s, sizeof s, "Joining %s...", wifi.ssid); return s;
    case CVNET_WIFI_OFFLINE: {
        const cvnet_job_t j = {.kind = CVNET_JOB_JOIN, .why = wifi.why};
        snprintf(s, sizeof s, "Can't join %s. %s", wifi.ssid, cvnet_words(CVNET_E_ADAPTER, &j));
        return s;
    }
    default: return "Wi-Fi isn't set up. Press 1 to pick your network.";
    }
}

// ---- what the app is doing --------------------------------------------------------------------
enum {
    M_NO_CARD,                          // the card didn't mount
    M_SCAN,                             // reading the card's plugins
    M_RECOVER,                          // finishing updates a cut stopped
    M_WAIT_NET,                         // waiting for Wi-Fi, or for 2 after the site failed
    M_GET_REG, M_GET_FW,                // the site's lists
    M_LIST,                             // the list, to tick
    M_INSTALL,                          // installing the ticked ones
    M_WIFI, M_PASSWORD, M_JOINING,      // Wi-Fi setup
};
static int mode, back_to;
static const char *card_why = "";
static char status[120];
static uint8_t status_ink = C_WHITE;
static bool want_reg = true;            // the site's lists to get, when online
static bool reg_ok;                     // the lists are in
static bool asked_wifi;                 // the Wi-Fi screen came up on its own once
static int recover_k, recovered;
static bool recovering;                 // (the second reading of the card, after the leftovers)
static char note[33];

static void __attribute__((format(printf, 2, 3))) set_status(uint8_t fg, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status, sizeof status, fmt, ap);
    va_end(ap);
    status_ink = fg;
}

// ---- the list on the screen -------------------------------------------------------------------
enum { R_ACTION, R_HEAD, R_ITEM };
typedef struct {
    uint8_t kind;
    uint8_t list;                       // R_HEAD
    int16_t item;                       // R_ITEM
} row_t;
static row_t lrows[ITEMS_MAX + 16];
static int nrows, cursor, top;
#define LIST_TOP 4
#define LIST_ROWS 13                    // rows 4 to 16

static const char *const titles[] = {"", "Updates", "More plugins", "On the card twice", "Newer than this site",
                                     "Not on this site", "Can't be read", "Up to date"};

static bool fw_offered(void) { return fw_state == FW_OLD || fw_state == FW_OLDER_THAN_121; }

static bool tickable(const item_t *it) {
    if (it->state != ST_NONE) return false;     // done, or failed: 2 checks the card again
    if (it->list == L_UPDATE) return true;
    if (it->list == L_FRESH) return !it->clash;
    if (it->list == L_FIRMWARE) return fw_offered();
    return false;
}

static int ticked_count(void) {
    int n = 0;
    for (int i = 0; i < nitems; i++) n += items[i].ticked && tickable(&items[i]);
    return n;
}

static void build_rows(void) {
    nrows = 0;
    lrows[nrows++] = (row_t){R_ACTION, 0, -1};
    int list = -1;
    for (int i = 0; i < nitems; i++) {
        if (items[i].list != list) {
            list = items[i].list;
            if (list != L_FIRMWARE) lrows[nrows++] = (row_t){R_HEAD, (uint8_t)list, -1};
        }
        lrows[nrows++] = (row_t){R_ITEM, 0, (int16_t)i};
    }
    cursor = top = 0;
}

static void move_cursor(int d) {
    int c = cursor;
    do {
        c += d;
        if (c < 0 || c >= nrows) {
            if (d < 0) top = 0;         // (the headings above the first item)
            return;
        }
    } while (lrows[c].kind == R_HEAD);
    cursor = c;
    if (cursor - 1 >= 0 && lrows[cursor - 1].kind == R_HEAD && cursor - 1 < top) top = cursor - 1;
    if (cursor < top) top = cursor;
    if (cursor >= top + LIST_ROWS) top = cursor - LIST_ROWS + 1;
}

static const char *state_words(const item_t *it) {
    switch (it->state) {
    case ST_WAITING: return "Waiting";
    case ST_DOWNLOADING: return it->said[0] ? it->said : "Downloading";
    case ST_CHECKING: return "Checking";
    case ST_WRITING: return it->said[0] ? it->said : "Writing";
    case ST_DONE: return it->said;
    case ST_FAILED: return "Didn't work";
    default: return NULL;
    }
}

static void item_line(const item_t *it, char *out) {
    const char *box = tickable(it) ? (it->ticked ? "[x]" : "[ ]") : "   ";
    char right[32] = "";
    const char *st = state_words(it);
    const card_plugin_t *cp = it->card >= 0 ? &card_plugins[it->card] : NULL;
    const reg_plugin_t *rp = it->reg >= 0 ? &reg_plugins[it->reg] : NULL;
    if (st) {
        snprintf(right, sizeof right, "%s", st);
    } else {
        switch (it->list) {
        case L_FIRMWARE:
            snprintf(right, sizeof right, "%.8s > %.8s", card_firmware[0] ? card_firmware : "?", reg_fw.version);
            if (fw_state == FW_NEWEST) snprintf(right, sizeof right, "%s", card_firmware);
            break;
        case L_UPDATE: snprintf(right, sizeof right, "%.8s > %.8s", cp->h.version, rp->version); break;
        case L_FRESH: snprintf(right, sizeof right, "%s", it->clash ? "name taken" : rp->version); break;
        case L_TWICE: snprintf(right, sizeof right, "2 copies"); break;
        case L_BAD: break;
        default: snprintf(right, sizeof right, "%s%s", cp->h.version, it->list == L_CURRENT && !it->released ? "*" : ""); break;
        }
    }
    const int rw = (int)strlen(right);
    const int nw = COLS - 5 - rw;
    snprintf(out, COLS + 1, "%s %-*.*s %s", box, nw, nw, item_name(it), right);
}

static void detail_of(const item_t *it, char *out, int max) {
    const card_plugin_t *cp = it->card >= 0 ? &card_plugins[it->card] : NULL;
    const reg_plugin_t *rp = it->reg >= 0 ? &reg_plugins[it->reg] : NULL;
    char path[DIR_LEN + FILE_LEN];
    if (it->state == ST_FAILED || (it->state == ST_DONE && it->list == L_FIRMWARE)) {
        snprintf(out, (size_t)max, "%s", it->list == L_FIRMWARE && it->state == ST_DONE ?
                 "PARROTCART.UF2 is on the card. Press RESET: the menu installs it." : it->why);
        return;
    }
    switch (it->list) {
    case L_FIRMWARE:
        if (fw_state == FW_NEWEST) snprintf(out, (size_t)max, "Your cart has firmware %s, the newest.", card_firmware);
        else if (fw_state == FW_OLD) snprintf(out, (size_t)max, "Your cart has firmware %s. The newest is %s.", card_firmware, reg_fw.version);
        else if (fw_state == FW_OLDER_THAN_121) snprintf(out, (size_t)max, "Your cart's firmware is older than 1.21. The newest is %s.", reg_fw.version);
        else snprintf(out, (size_t)max, "We can't tell if your cart has the newest firmware, %s.", reg_fw.version);
        return;
    case L_UPDATE:
        if (rp->news && reg_str(rp->news)[0]) snprintf(out, (size_t)max, "New: %s", reg_str(rp->news));
        else card_path(cp, out, max);
        return;
    case L_FRESH:
        if (it->clash) snprintf(out, (size_t)max, "%s/%s is already on your card.", reg_folders[rp->folder] + 1, rp->file);
        else snprintf(out, (size_t)max, "Goes in %s. %s", reg_folders[rp->folder] + 1, rp->news ? reg_str(rp->news) : "");
        return;
    case L_TWICE: {
        char b[DIR_LEN + FILE_LEN];
        card_path(cp, path, sizeof path);
        card_path(&card_plugins[it->card2], b, sizeof b);
        snprintf(out, (size_t)max, "%.70s and %.70s. Delete one and press 2.", path, b);
        return;
    }
    case L_NEWER: snprintf(out, (size_t)max, "Yours is newer than ours (%s), so we left it alone.", rp->version); return;
    case L_UNKNOWN:
        card_path(cp, path, sizeof path);
        snprintf(out, (size_t)max, "%s is a test build or from another place.", path);
        return;
    case L_BAD:
        card_path(cp, path, sizeof path);
        snprintf(out, (size_t)max, "%s: %s", path, cp->h.code == CVP_EMAGIC ? "It isn't a plugin." :
                 cp->h.code == CVP_ESIZE ? "The file is cut short." : "Its ID is bad.");
        return;
    default:
        card_path(cp, path, sizeof path);
        snprintf(out, (size_t)max, "%s%s", path, it->released ? "" : ". A different build of this version.");
        return;
    }
}

static void show_found(int row) {
    if (card_n == 0) say(row, C_WHITE, C_BLACK, "We didn't find any plugins on your SD card.");
    else if (card_n == 1) say(row, C_WHITE, C_BLACK, "We found 1 plugin on your SD card.");
    else say(row, C_WHITE, C_BLACK, "We found %d plugins on your SD card.", card_n);
}

static void show_list(void) {
    int updates = 0;
    for (int i = 0; i < nitems; i++) updates += items[i].list == L_UPDATE;
    show_found(2);
    if (updates == 0) say(3, C_WHITE, C_BLACK, "%s", card_n ? "None of them need an update." : "");
    else if (updates == 1) say(3, C_WHITE, C_BLACK, "1 has an update.");
    else say(3, C_WHITE, C_BLACK, "%d have updates.", updates);
    for (int r = 0; r < LIST_ROWS; r++) {
        const int k = top + r, row = LIST_TOP + r;
        if (k >= nrows) {
            say(row, C_WHITE, C_BLACK, "%s", "");
            continue;
        }
        const row_t *lr = &lrows[k];
        const bool at = k == cursor;
        if (lr->kind == R_ACTION) {
            const uint8_t fg = at ? C_BLACK : C_LYELLOW, bg = at ? C_LYELLOW : C_BLACK;
            const int n = ticked_count();
            if (mode == M_INSTALL) say(row, fg, bg, "    Updating the SD card...");
            else if (n == 0) say(row, fg, bg, "    Nothing ticked");
            else if (n == 1) say(row, fg, bg, "    Update the SD card: 1 ticked");
            else say(row, fg, bg, "    Update the SD card: %d ticked", n);
        } else if (lr->kind == R_HEAD) {
            say(row, C_LBLUE, C_BLACK, "%s", titles[lr->list]);
        } else {
            const item_t *it = &items[lr->item];
            char s[COLS + 1];
            item_line(it, s);
            const uint8_t fg = it->state == ST_FAILED ? C_LRED : it->state == ST_DONE ? C_LGREEN :
                               it->list >= L_TWICE ? C_GRAY : C_WHITE;
            say(row, at ? C_BLACK : fg, at ? C_WHITE : C_BLACK, "%s", s);
        }
    }
    blank(17, 17);
    char d[200] = "";
    if (lrows[cursor].kind == R_ITEM) detail_of(&items[lrows[cursor].item], d, sizeof d);
    else if (mode == M_LIST) snprintf(d, sizeof d, "%s", ticked_count() ? "Press fire to download and install the ticked ones." :
                                                           "Tick what you want with fire.");
    wrap2(18, C_GRAY, d);
}

// ---- installing ---------------------------------------------------------------------------------
enum { I_DOWNLOAD, I_PLACE };
static struct {
    int item;                           // items[], -1 between
    int phase;                          // I_*
    bool second;                        // on download.from (the GitHub release) now
    char dir[DIR_LEN], name[FILE_LEN], part[FILE_LEN + 8];
    uint32_t size;
    int done, failed;
    bool self;                          // the app updated itself
} ins;

static const char *const W_WRITE = "We couldn't write to the card. Check that it isn't locked.";
static const char *const W_MATCH = "The download didn't match this site's file, so we left your copy alone.";

static void fail_item(item_t *it, const char *why) {
#ifdef UPDATES_LOG
    printf("failed: %s: %s\n", item_name(it), why);
#endif
    it->state = ST_FAILED;
    it->why = why;
    ins.failed++;
    ins.item = -1;
}

// The file system makes a file on FAT16 or FAT32 in one go of 256 clusters
// at most (sdplayer/fsro.c's ALLOC_MAX): 1 MB in 4K clusters, 8 MB in the
// 32K clusters most cards have. exFAT has no such limit.
static bool too_big(uint32_t size) {
    if (card_fs.type == FS_EXFAT) return false;
    const uint32_t cluster = 512u << card_fs.spc_shift;
    return (size + cluster - 1) / cluster > 256;
}

// The adapter, or its Wi-Fi, went away: nothing to blame on the file
static bool adapter_gone(int r, const cvnet_job_t *j) {
    return r == CVNET_E_LOST || r == CVNET_E_NO_ADAPTER || r == CVNET_E_TIMEOUT ||
           (r == CVNET_E_ADAPTER && j && j->why == CVNET_GET_NO_WIFI);
}

// The server's fault, or the file's: the GitHub release's copy may do
static bool server_fault(int r, const cvnet_job_t *j) {
    return r == CVNET_E_SIZE || r == CVNET_E_SHA ||
           (r == CVNET_E_ADAPTER && j->why != CVNET_GET_CANCELLED && j->why != CVNET_GET_MEMORY);
}

// The adapter went: the run stops, and what is left stays ticked for # to go on
static void stop_install(int r, const cvnet_job_t *j) {
    for (int i = 0; i < nitems; i++)
        if (items[i].state == ST_WAITING || items[i].state == ST_DOWNLOADING) {
            items[i].state = ST_NONE;
            items[i].said[0] = 0;
        }
    ins.item = -1;
    mode = M_LIST;
    set_status(C_LRED, "%s Press # to go on.", cvnet_words(r, j));
    if (ins.done) {
        snprintf(note, sizeof note, "Online Updater: %d updated", ins.done);
        cvk_note(note);
    }
}

static bool start_download(item_t *it) {
    const reg_plugin_t *rp = it->reg >= 0 ? &reg_plugins[it->reg] : NULL;
    const char *url;
    const uint8_t *sha;
    if (it->list == L_FIRMWARE) {
        url = reg_fw.url;
        ins.size = reg_fw.size;
        sha = reg_fw.sha256;
    } else {
        url = reg_str(ins.second ? rp->from : rp->url);
        ins.size = rp->size;
        sha = rp->sha256;
    }
    if (too_big(ins.size)) {
        fail_item(it, "The card's clusters are too small for this file. Format the card with 32 KB clusters.");
        return false;
    }
    card_delete(ins.dir, ins.part);     // (one a cut left)
    const int r = cvnet_get_file(url, &card_fs, ins.dir, ins.part, ins.size, sha);
    if (r == CVNET_BUSY) {
        it->state = ST_DOWNLOADING;
        it->said[0] = 0;
        ins.phase = I_DOWNLOAD;
        return true;
    }
    if (adapter_gone(r, NULL)) {
        stop_install(r, NULL);
        return true;
    }
    fail_item(it, r == CVNET_E_FULL ? "The card is full." : r == CVNET_E_CARD || r == CVNET_E_EXISTS ? W_WRITE :
                  cvnet_words(r, NULL));
    return false;
}

static void install_done(void) {
    ins.item = -1;
    mode = M_LIST;
    if (ins.done && !ins.failed)
        set_status(C_LGREEN, ins.done == 1 ? "Done. 1 file is new on your SD card." : "Done. %d files are new on your SD card.", ins.done);
    else if (ins.done)
        set_status(C_LYELLOW, "%d done, %d didn't work. Press 2 to check again.", ins.done, ins.failed);
    else
        set_status(C_LRED, "%s", "It didn't work. The list says why. Press 2 to check again.");
    if (ins.self) snprintf(status + strlen(status), sizeof status - strlen(status), " The new updater starts next time.");
    snprintf(note, sizeof note, "Online Updater: %d updated", ins.done);
    cvk_note(ins.done ? note : NAME);
}

static void next_install(void) {
    for (int i = 0; i < nitems; i++) {
        item_t *it = &items[i];
        if (it->state != ST_WAITING) continue;
        ins.item = i;
        ins.second = false;
        if (it->list == L_FIRMWARE) {
            snprintf(ins.dir, sizeof ins.dir, "/");
            snprintf(ins.name, sizeof ins.name, "PARROTCART.UF2");
        } else if (it->list == L_UPDATE) {
            const card_plugin_t *cp = &card_plugins[it->card];
            snprintf(ins.dir, sizeof ins.dir, "%s", card_dirs[cp->dir]);
            snprintf(ins.name, sizeof ins.name, "%s", cp->file);
        } else {
            const reg_plugin_t *rp = &reg_plugins[it->reg];
            snprintf(ins.dir, sizeof ins.dir, "%s", reg_folders[rp->folder]);
            snprintf(ins.name, sizeof ins.name, "%s", rp->file);
            if (card_mkdirs(ins.dir) != FS_OK) {
                fail_item(it, W_WRITE);
                continue;
            }
        }
        snprintf(ins.part, sizeof ins.part, "%s.PART", ins.name);
        char mark[FILE_LEN + 8];
        snprintf(mark, sizeof mark, "%s.OK", ins.name);
        if (it->list != L_FIRMWARE && card_exists(ins.dir, mark, NULL)) {   // an update that didn't finish: 2 finishes it
            fail_item(it, "An update of this one didn't finish. Press 2 to check again.");
            continue;
        }
        if (start_download(it)) return;
    }
    install_done();
}

static void install_step(void) {
    if (ins.item < 0) return;
    item_t *it = &items[ins.item];
    if (ins.phase == I_DOWNLOAD) {
        cvnet_job_t j;
        const int r = cvnet_job(&j);
        if (r == CVNET_BUSY) {
            if (j.phase == CVNET_PHASE_CHECKING) it->state = ST_CHECKING;
            else snprintf(it->said, sizeof it->said, "Downloading %u%%", ins.size ? (unsigned)(100ull * j.got / ins.size) : 0);
            return;
        }
        if (adapter_gone(r, &j)) {
            stop_install(r, &j);
            return;
        }
        if (r != CVNET_OK) {
            const bool card = r == CVNET_E_CARD || r == CVNET_E_FULL || r == CVNET_E_EXISTS;
            if (server_fault(r, &j) && !ins.second && it->list != L_FIRMWARE && reg_plugins[it->reg].from) {
                ins.second = true;      // the GitHub release's copy, checked the same way
                if (start_download(it)) return;
                next_install();
                return;
            }
            fail_item(it, r == CVNET_E_SHA || r == CVNET_E_SIZE ? W_MATCH : r == CVNET_E_FULL ? "The card is full." :
                          card ? W_WRITE : cvnet_words(r, &j));
            next_install();
            return;
        }
        if (it->list == L_FIRMWARE) {   // the menu installs it from the root: the old file out, this one in
            const int d = card_delete("/", ins.name);
            if ((d != FS_OK && d != FS_ENOFILE) || card_rename("/", ins.part, ins.name) != FS_OK) {
                fail_item(it, W_WRITE);
            } else {
                it->state = ST_DONE;
                snprintf(it->said, sizeof it->said, "On the card");
                ins.done++;
                ins.item = -1;
            }
            next_install();
            return;
        }
        // the plugin, and the version, the registry says
        static uint8_t head[512];
        cvp_t h;
        uint32_t size = 0;
        card_head(ins.dir, ins.part, head, &size);
        cvp_parse(head, size, &h);
        const reg_plugin_t *rp = &reg_plugins[it->reg];
        if (h.code != CVP_OK || strcmp(h.id, rp->id) || strcmp(h.version, rp->version)) {
            card_delete(ins.dir, ins.part);
            fail_item(it, W_MATCH);
            next_install();
            return;
        }
        if (card_mark(ins.dir, ins.name, ins.size, j.sha256) != FS_OK) {
            card_delete(ins.dir, ins.part);
            fail_item(it, W_WRITE);
            next_install();
            return;
        }
        card_place_start(ins.dir, ins.name, true);
        it->state = ST_WRITING;
        it->said[0] = 0;
        ins.phase = I_PLACE;
        return;
    }
    const int r = card_job_step();
    if (r == CARD_BUSY) {
        snprintf(it->said, sizeof it->said, "Writing %d%%", card_job_percent());
        return;
    }
    if (r == CARD_DONE) {
        it->state = ST_DONE;
        if (it->list == L_FRESH) snprintf(it->said, sizeof it->said, "Added");
        else snprintf(it->said, sizeof it->said, "Updated to %s", reg_plugins[it->reg].version);
        if (!strcmp(reg_plugins[it->reg].id, SELF_ID)) ins.self = true;
        ins.done++;
        ins.item = -1;
    } else {
        fail_item(it, r == CARD_E_FULL ? "The card is full." :
                      r == CARD_E_MATCH ? "The file on the card doesn't match the download. Try again." : W_WRITE);
    }
    next_install();
}

static void start_install(void) {
    ins.done = ins.failed = 0;
    ins.self = false;
    int n = 0;
    for (int i = 0; i < nitems; i++)
        if (items[i].ticked && tickable(&items[i])) {
            items[i].state = ST_WAITING;
            items[i].said[0] = 0;
            items[i].why = "";
            n++;
        }
    if (!n) return;
    if (!cvnet_adapter() || wifi.state != CVNET_WIFI_ONLINE) {
        for (int i = 0; i < nitems; i++)
            if (items[i].state == ST_WAITING) items[i].state = ST_NONE;
        set_status(C_LRED, "%s", wifi_long());
        return;
    }
    mode = M_INSTALL;
    set_status(C_WHITE, "%s", "Leave the cart on until it's done.");
    next_install();
}

// ---- the site's lists --------------------------------------------------------------------------
static bool reg_sink(void *ctx, const uint8_t *d, uint32_t n) { (void)ctx; return reg_feed(d, n); }
static bool fw_sink(void *ctx, const uint8_t *d, uint32_t n) { (void)ctx; return fw_feed(d, n); }

static void get_registry(void) {
    want_reg = false;
    reg_ok = false;
    reg_start();
    const int r = cvnet_get(REG_URL, reg_sink, NULL, 4u * 1024 * 1024);
    if (r == CVNET_BUSY) {
        mode = M_GET_REG;
        set_status(C_WHITE, "%s", "Getting the list of plugins...");
    } else {
        set_status(C_LRED, "%s Press 2 to try again.", cvnet_words(r, NULL));
    }
}

static void show_lists(void) {
    reg_compare();
    build_rows();
#ifdef UPDATES_LOG
    for (int i = 0; i < nitems; i++) {
        char line[COLS + 1], d[200];
        item_line(&items[i], line);
        detail_of(&items[i], d, sizeof d);
        printf("item %s|%s|%s\n", titles[items[i].list][0] ? titles[items[i].list] : "Firmware", line, d);
    }
#endif
    mode = M_LIST;
    status[0] = 0;
    if (reg_more) set_status(C_LYELLOW, "%s", "The site has more plugins than we can show.");
    if (card_more) set_status(C_LYELLOW, "%s", "The card has more plugins than we can look at.");
    if (recovered) set_status(C_LGREEN, recovered == 1 ? "We finished 1 update that a cut stopped." :
                                                         "We finished %d updates that a cut stopped.", recovered);
    recovered = 0;
}

// the card again, then the site
static void start_check(void) {
    if (mode == M_NO_CARD) {
        card_why = card_mount();
        if (card_why) return;
    }
    mode = M_SCAN;
    want_reg = true;
    recovering = false;
    recover_k = 0;
    status[0] = 0;
    card_scan_start();
}

// ---- Wi-Fi setup ---------------------------------------------------------------------------------
#define NETS 24
static cvnet_net_t nets[NETS];
static int nnets, net_cursor, net_top;
static bool scanning, forgetting;
static char join_ssid[33], password[64];
static int pw_len;
#define NET_TOP 4
#define NET_ROWS 12                     // rows 4 to 15

static void start_scan(void) {
    const int r = cvnet_scan();
    scanning = r == CVNET_BUSY;
    if (scanning) set_status(C_WHITE, "%s", "Looking for networks...");
    else set_status(C_LRED, "%s", cvnet_words(r, NULL));
}

static void open_wifi(void) {
    back_to = mode;
    mode = M_WIFI;
    nnets = net_cursor = net_top = 0;
    start_scan();
}

static void leave_wifi(void) {
    if (scanning || forgetting) cvnet_cancel();
    scanning = forgetting = false;
    mode = back_to;
    status[0] = 0;
}

static void show_wifi(void) {
    say(1, C_LYELLOW, C_BLACK, "Wi-Fi");
    if (!cvnet_adapter()) wrap2(2, C_WHITE, "No Wi-Fi adapter. Plug it into the USB hub.");
    else if (wifi.state == CVNET_WIFI_NONE) wrap2(2, C_WHITE, "Pick your network.");
    else wrap2(2, C_WHITE, wifi_long());
    for (int r = 0; r < NET_ROWS; r++) {
        const int k = net_top + r;
        if (k >= nnets) {
            say(NET_TOP + r, C_WHITE, C_BLACK, "%s", "");
            continue;
        }
        const bool at = k == net_cursor;
        say(NET_TOP + r, at ? C_BLACK : C_WHITE, at ? C_WHITE : C_BLACK, " %-28.28s %s %s", nets[k].ssid,
            nets[k].secure ? "    " : "open", bars(nets[k].rssi));
    }
    blank(16, 17);
    wrap2(18, C_GRAY, nnets ? "Pick your network with the stick and press fire." :
                      scanning || !cvnet_adapter() ? "" : "No networks found. Press 2 to look again.");
}

static void join_now(void) {
    const int r = cvnet_join(join_ssid, password, true);
    if (r == CVNET_BUSY) {
        mode = M_JOINING;
        set_status(C_WHITE, "Joining %s...", join_ssid);
    } else {
        set_status(C_LRED, "%s", cvnet_words(r, NULL));
    }
}

static void wifi_event(const ev_t *e) {
    if (e->kind == EV_UP && net_cursor > 0) net_cursor--;
    if (e->kind == EV_DOWN && net_cursor + 1 < nnets) net_cursor++;
    if (net_cursor < net_top) net_top = net_cursor;
    if (net_cursor >= net_top + NET_ROWS) net_top = net_cursor - NET_ROWS + 1;
    if ((e->kind == EV_FIRE || e->kind == EV_ENTER) && nnets && !scanning && !forgetting) {
        snprintf(join_ssid, sizeof join_ssid, "%s", nets[net_cursor].ssid);
        memset(password, 0, sizeof password);
        pw_len = 0;
        if (nets[net_cursor].secure) {
            mode = M_PASSWORD;
            set_status(C_WHITE, "Type the password for %s.", join_ssid);
        } else {
            join_now();
        }
    }
    if (e->kind == EV_KEY && e->key == 2 && !scanning && !forgetting) start_scan();
    if (e->kind == EV_KEY && e->key == 3 && !scanning && !forgetting) {
        const int r = cvnet_forget();
        forgetting = r == CVNET_BUSY;
        if (forgetting) set_status(C_WHITE, "%s", "Forgetting the network...");
        else set_status(C_LRED, "%s", cvnet_words(r, NULL));
    }
    if ((e->kind == EV_KEY && e->key == 0) || e->kind == EV_ESC) leave_wifi();
}

// the on-screen keyboard: four rows of characters and a row of buttons
static const char *const kb_lower[4] = {"1234567890-=", "qwertyuiop[]", "asdfghjkl;'\\", "zxcvbnm,./`"};
static const char *const kb_upper[4] = {"!@#$%^&*()_+", "QWERTYUIOP{}", "ASDFGHJKL:\"|", "ZXCVBNM<>?~"};
static const char *const kb_buttons[5] = {"Shift", "Space", "Delete", "Join", "Back"};
static int kb_x, kb_y;
static bool kb_shift;
#define KB_TOP 5

static int kb_width(int y) { return y < 4 ? (int)strlen(kb_lower[y]) : 5; }

static void type_char(int c) {
    if (pw_len < 63) {
        password[pw_len++] = (char)c;
        password[pw_len] = 0;
    }
}

static void delete_char(void) {
    if (pw_len) password[--pw_len] = 0;
}

static void back_to_wifi(void) {
    memset(password, 0, sizeof password);
    pw_len = 0;
    mode = M_WIFI;
    status[0] = 0;
}

static void password_event(const ev_t *e) {
    switch (e->kind) {
    case EV_UP: if (kb_y > 0) kb_y--; break;
    case EV_DOWN: if (kb_y < 4) kb_y++; break;
    case EV_LEFT: if (kb_x > 0) kb_x--; break;
    case EV_RIGHT: kb_x++; break;
    case EV_CHAR: type_char(e->key); break;
    case EV_BACK: delete_char(); break;
    case EV_ENTER: join_now(); break;
    case EV_ESC: back_to_wifi(); break;
    case EV_KEY:
        if (e->key == CVIN_STAR) delete_char();
        if (e->key == CVIN_HASH) join_now();
        if (e->key == 0) back_to_wifi();
        break;
    case EV_FIRE:
        if (kb_y < 4) type_char((kb_shift ? kb_upper : kb_lower)[kb_y][kb_x]);
        else if (kb_x == 0) kb_shift = !kb_shift;
        else if (kb_x == 1) type_char(' ');
        else if (kb_x == 2) delete_char();
        else if (kb_x == 3) join_now();
        else back_to_wifi();
        break;
    }
    if (kb_x >= kb_width(kb_y)) kb_x = kb_width(kb_y) - 1;
}

static void show_password(void) {
    say(1, C_LYELLOW, C_BLACK, "Password for %.27s", join_ssid);
    blank(2, 2);
    say(3, C_WHITE, C_BLACK, "> %s_", pw_len > 36 ? password + pw_len - 36 : password);
    blank(4, 4);
    for (int y = 0; y < 5; y++) {
        char s[COLS + 1];
        int from = -1, to = -1;
        memset(s, ' ', COLS);
        s[COLS] = 0;
        if (y < 4) {
            const char *keys = (kb_shift ? kb_upper : kb_lower)[y];
            for (int k = 0; keys[k]; k++) {
                s[2 + 3 * k + 1] = keys[k];
                if (y == kb_y && k == kb_x) from = 2 + 3 * k, to = 2 + 3 * k + 2;
            }
        } else {
            int x = 1;
            for (int k = 0; k < 5; k++) {
                const char *b = k == 0 && kb_shift ? "SHIFT" : kb_buttons[k];
                const int n = (int)strlen(b);
                memcpy(s + x + 1, b, (size_t)n);
                if (y == kb_y && k == kb_x) from = x, to = x + n + 1;
                x += n + 3;
            }
        }
        say(KB_TOP + 2 * y, C_WHITE, C_BLACK, "%s", s);
        hi_from[KB_TOP + 2 * y] = (int8_t)from;
        hi_to[KB_TOP + 2 * y] = (int8_t)to;
        if (y < 4) blank(KB_TOP + 2 * y + 1, KB_TOP + 2 * y + 1);
    }
    blank(14, 15);
    wrap2(16, C_GRAY, "Or type it on a USB keyboard. It shows as you type, so you can check it.");
    blank(18, 19);
}

// ---- the screen, as the mode has it -----------------------------------------------------------------
static void show(void) {
    if (mode == M_WIFI || mode == M_JOINING) {
        show_wifi();
    } else if (mode == M_PASSWORD) {
        show_password();
    } else {
        const char *w = wifi_short();
        say(1, C_LYELLOW, C_BLACK, "%-*s%s", COLS - (int)strlen(w), NAME, w);
        if (mode == M_LIST || mode == M_INSTALL) {
            show_list();
        } else {
            blank(2, 19);
            if (mode == M_NO_CARD) {
                wrap2(3, C_LRED, card_why);
            } else if (mode == M_SCAN || mode == M_RECOVER) {
                say(3, C_WHITE, C_BLACK, "%s", "Reading the SD card...");
            } else {
                show_found(3);
                wrap2(5, C_WHITE, wifi_long());
                if (!cvnet_adapter())
                    wrap2(8, C_GRAY, "The adapter is a Raspberry Pi Pico 2 W with PARROTWIFI.UF2 on it, in a USB hub with power.");
            }
        }
    }
    wrap2(20, status_ink, status);
    const char *help = mode == M_LIST ? "#: update  1: Wi-Fi  2: check again" :
                       mode == M_INSTALL ? "" :
                       mode == M_WIFI ? "Fire: join  2: again  3: forget  0: back" :
                       mode == M_PASSWORD ? "Fire: type  *: delete  #: join  0: back" :
                       mode == M_JOINING ? "" :
                       mode == M_NO_CARD ? "1: Wi-Fi  2: try again" : "1: Wi-Fi  2: check again";
    say(22, C_GRAY, C_BLACK, "%s", help);
}

// ---- events ----------------------------------------------------------------------------------------
static void list_event(const ev_t *e) {
    if (e->kind == EV_UP) move_cursor(-1);
    if (e->kind == EV_DOWN) move_cursor(1);
    if (e->kind == EV_FIRE || e->kind == EV_ENTER || (e->kind == EV_CHAR && e->key == ' ')) {
        if (lrows[cursor].kind == R_ACTION) {
            start_install();
        } else if (lrows[cursor].kind == R_ITEM) {
            item_t *it = &items[lrows[cursor].item];
            if (tickable(it)) it->ticked = !it->ticked;
        }
    }
    if (e->kind == EV_KEY && e->key == CVIN_HASH) start_install();
}

static void event(ev_t e) {
    if (mode == M_PASSWORD) {
        password_event(&e);
        return;
    }
    if (e.kind == EV_CHAR) {            // a USB keyboard's keypad keys
        if (e.key >= '0' && e.key <= '9') e = (ev_t){EV_KEY, e.key - '0'};
        else if (e.key == '*') e = (ev_t){EV_KEY, CVIN_STAR};
        else if (e.key == '#') e = (ev_t){EV_KEY, CVIN_HASH};
    }
    if (mode == M_WIFI) {
        wifi_event(&e);
        return;
    }
    if (mode == M_JOINING || mode == M_INSTALL || mode == M_SCAN || mode == M_RECOVER || mode == M_GET_REG ||
        mode == M_GET_FW)
        return;
    if (e.kind == EV_KEY && e.key == 1) {
        open_wifi();
        return;
    }
    if (e.kind == EV_KEY && e.key == 2) {
        start_check();
        return;
    }
    if (mode == M_LIST) list_event(&e);
}

// ---- the step ---------------------------------------------------------------------------------------
static void step(void) {
    cvnet_wifi(&wifi);
    switch (mode) {
    case M_SCAN: {
        if (!card_scan_step()) break;
        if (!recovering && card_leftovers() > 0) {      // updates a cut stopped: finish them first
            mode = M_RECOVER;
            recover_k = 0;
            set_status(C_LYELLOW, "%s", "Finishing an update that a cut stopped...");
            const char *dir, *name;
            card_leftover(0, &dir, &name);
            card_place_start(dir, name, false);
            break;
        }
        card_delete("/", "PARROTCART.UF2.PART");        // a firmware download a cut stopped
        recovering = false;
        if (status_ink == C_LYELLOW) status[0] = 0;
        mode = M_WAIT_NET;
        break;
    }
    case M_RECOVER: {
        const int r = card_job_step();
        if (r == CARD_BUSY) break;
        if (r == CARD_DONE) recovered++;
        const char *dir, *name;
        if (card_leftover(++recover_k, &dir, &name)) {
            card_place_start(dir, name, false);
            break;
        }
        recovering = true;                              // the card again, as it is now
        card_scan_start();
        mode = M_SCAN;
        break;
    }
    case M_WAIT_NET:
        if (cvnet_adapter() && wifi.state == CVNET_WIFI_NONE && !asked_wifi) {
            asked_wifi = true;          // no network saved yet: the Wi-Fi screen, once
            open_wifi();
        } else if (want_reg && cvnet_adapter() && wifi.state == CVNET_WIFI_ONLINE) {
            get_registry();
        } else if (!want_reg && reg_ok) {
            show_lists();
        }
        break;
    case M_GET_REG: {
        cvnet_job_t j;
        const int r = cvnet_job(&j);
        if (r == CVNET_BUSY) {
            if (j.got) set_status(C_WHITE, "Getting the list of plugins... %lu KB", (unsigned long)(j.got / 1024));
            break;
        }
        if (r != CVNET_OK || !reg_end()) {
            mode = M_WAIT_NET;
            if (r == CVNET_OK) set_status(C_LRED, "%s", "The list of plugins didn't read. Press 2 to try again.");
            else set_status(C_LRED, "We couldn't get the list of plugins. %s Press 2 to try again.", cvnet_words(r, &j));
            break;
        }
        fw_start();
        if (cvnet_get(FW_URL, fw_sink, NULL, 16384) == CVNET_BUSY) {
            mode = M_GET_FW;
        } else {
            reg_fw.ok = false;
            reg_ok = true;
            show_lists();
        }
        break;
    }
    case M_GET_FW: {
        const int r = cvnet_job(NULL);
        if (r == CVNET_BUSY) break;
        if (r != CVNET_OK) reg_fw.ok = false;           // no firmware line, as on the site
        else fw_end();
        reg_ok = true;
        show_lists();
        break;
    }
    case M_INSTALL:
        install_step();
        break;
    case M_WIFI: {
        if (!scanning && !forgetting) break;
        cvnet_job_t j;
        const int r = cvnet_job(&j);
        if (r == CVNET_BUSY) break;
        if (scanning && r == CVNET_OK) {
            nnets = cvnet_scan_list(nets, NETS);
            net_cursor = net_top = 0;
            for (int k = 0; k < nnets; k++)             // the saved one, if it's here
                if (wifi.saved && !strcmp(nets[k].ssid, wifi.ssid)) net_cursor = k;
            if (net_cursor >= NET_ROWS) net_top = net_cursor - NET_ROWS + 1;
            status[0] = 0;
        } else if (forgetting && r == CVNET_OK) {
            set_status(C_WHITE, "%s", "The adapter forgot the network.");
        } else {
            set_status(C_LRED, "%s", cvnet_words(r, &j));
        }
        scanning = forgetting = false;
        break;
    }
    case M_JOINING: {
        cvnet_job_t j;
        const int r = cvnet_job(&j);
        if (r == CVNET_BUSY) break;
        if (r == CVNET_OK) {
            memset(password, 0, sizeof password);       // (the adapter keeps it now)
            pw_len = 0;
            set_status(C_LGREEN, "Joined %s. The adapter joins it on its own from now on.", join_ssid);
            mode = back_to == M_LIST || back_to == M_NO_CARD ? back_to : M_WAIT_NET;
            if (!reg_ok) want_reg = true;
        } else {
            set_status(C_LRED, "%s", cvnet_words(r, &j));
            mode = j.why == CVNET_WHY_PASSWORD ? M_PASSWORD : M_WIFI;
        }
        break;
    }
    }
}

// The tests' view of the screen (test/run.sh builds with UPDATES_LOG): each
// row as it changes, on the standard output.
#ifdef UPDATES_LOG
static void log_rows(uint32_t t) {
    static char was[ROWS][COLS + 1];
    for (int r = 0; r < ROWS; r++)
        if (strcmp(was[r], text[r])) {
            memcpy(was[r], text[r], sizeof was[r]);
            printf("%8lu %2d|%s\n", (unsigned long)(t / 1000), r, text[r]);
        }
}
#else
#define log_rows(t) ((void)0)
#endif

// ---- the screen ------------------------------------------------------------------------------------
static cvs_t screen;
static uint8_t list[CVS_LIST_MAX];

static void draw(canvas_t *c, bool all, void *ctx) {
    (void)all;
    (void)ctx;
    for (int r = 0; r < ROWS; r++) {
        if (hi_from[r] < 0) {
            cvfont_line(c, 8, 8 * r, COLS, text[r], ink[r], paper[r]);
            continue;
        }
        char s[COLS + 1];               // the cursor's cells in the row's two colours the other way round
        const size_t n = strlen(text[r]);
        memset(s, ' ', COLS);
        memcpy(s, text[r], n);
        s[COLS] = 0;
        for (int i = 0; i < COLS; i++) {
            const bool hi = i >= hi_from[r] && i <= hi_to[r];
            cvfont_char(c, 8 + CVFONT_W * i, 8 * r, s[i], hi ? paper[r] : ink[r], hi ? ink[r] : paper[r]);
        }
    }
}

int main(void) {
    static const cvk_config_t cfg = {rom_image, addr_line, data_bit, handoff_bin, HANDOFF_BIN_LEN};
    cvk_start(&cfg);
    cvs_init(&screen);
    cvin_init(&in);
    cvk_note(NAME);
    blank(0, ROWS - 1);
    cvusb_start();              // a host: the Wi-Fi adapter and a keyboard, on the hub
    card_why = card_mount();
    if (card_why) {
        mode = M_NO_CARD;
    } else {
        mode = M_SCAN;
        card_scan_start();
    }

    uint32_t t_step = 0;
    for (;;) {
        const uint32_t t = time_us_32();
        cvk_task(t);
        cvusb_task();
        cvnet_poll();           // the adapter's answers, and a download's writes to the card
        cvkey_t k;
        while (cvusb_key(&k)) key_in(&k);
        int kind;
        uint8_t bits;
        while (cvk_report(t, &kind, &bits)) {
            if (kind == REPORT_KIND_HELLO || kind == REPORT_KIND_ACK)
                cvs_report(&screen, kind == REPORT_KIND_HELLO, bits & 31, t);
            else
                cvin_report(&in, kind, bits);
        }
        const bool busy = mode == M_SCAN || mode == M_RECOVER || mode == M_INSTALL;
        if (busy) step();       // the card's work goes on every pass, a few sectors at a time
        if (t - t_step < 20000) continue;
        t_step = t;
        input_step(t);
        for (int i = 0; i < evq_n; i++) event(evq[i]);
        evq_n = 0;
        if (!busy) step();
        show();
        log_rows(t);
        const size_t n = cvs_update(&screen, draw, NULL, list, sizeof list, t);
        if (n) cvk_list(list, n, screen.out_full, screen.seq);
    }
}
