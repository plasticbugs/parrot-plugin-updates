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
// Wi-Fi setup, from a phone or on the TV. With Parrot Wi-Fi 0.2.0 and later
// the adapter starts a Wi-Fi network of its own: the screen shows its name,
// password and a QR code for a phone's camera, the phone's sign-in page
// lists the networks, and the person picks theirs and types its password
// there. That password goes from the phone to the adapter and never comes
// to the cart. Or, on the TV, the networks in range are listed and the
// password is typed on an on-screen keyboard or a USB keyboard on the hub.
// The adapter keeps the network in its own flash, never on the card.
//
// The adapter itself. A new Raspberry Pi Pico 2 W plugged into the hub
// comes up in its USB bootloader, and the app offers to put Parrot Wi-Fi on
// it: the firmware travels at the end of the app's own UPDATES.CVP
// (pico/uf2.py), and PICO_UF2 (cvpico.h) writes it, to that bootloader and
// nothing else. An adapter older than that firmware is offered the update:
// it restarts in its bootloader when asked (BOOTSEL), or with its button.
//
// Made with the kit's tools/new-plugin.py, and the SDK's NET (cvnet.h) and
// PICO_UF2 (cvpico.h).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pico/stdlib.h"

#include "cvfont.h"
#include "cvinput.h"
#include "cvkernel.h"
#include "cvnet.h"
#include "cvpico.h"
#include "cvscreen.h"
#include "cvsd.h"
#include "cvusb.h"
#include "handoff.h"
#include "rom_image.h"

#include "card.h"
#include "firmware.h"
#include "qr.h"
#include "reg.h"
#include "sha256.h"
#include "uf2pick.h"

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

// Words that didn't fit the room they were given. Never on purpose: the
// tests fail on any (test/run.sh's words, and test/e2e reads "CUT" lines).
static unsigned cuts;
static void cut_seen(int row, const char *s) {
    cuts++;
#if defined(UPDATES_LOG) || defined(UPDATES_WORDS)
    printf("CUT %d|%s\n", row, s);
#else
    (void)row;
    (void)s;
#endif
}

static void __attribute__((format(printf, 4, 5))) say(int row, uint8_t fg, uint8_t bg, const char *fmt, ...) {
    char s[160];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    if (n > COLS) cut_seen(row, s);
    const size_t k = n < 0 ? 0 : n > COLS ? COLS : (size_t)n;
    memcpy(text[row], s, k);
    text[row][k] = 0;
    ink[row] = fg;
    paper[row] = bg;
    hi_from[row] = hi_to[row] = -1;
}

static void blank(int from, int to) {
    for (int r = from; r <= to; r++) say(r, C_WHITE, C_BLACK, "%s", "");
}

// The first row of s in w columns: its length, cut at the last space that
// fits or at a \n (in the middle of a word only if one word is wider than
// the row). *next: where the next row starts.
static int wrap_row(const char *s, int w, const char **next) {
    const int nl = (int)strcspn(s, "\n");
    int cut = nl;
    if (nl > w) {
        cut = w;
        while (cut > 0 && s[cut] != ' ') cut--;
        if (!cut) cut = w;
    }
    s += cut;
    if (*s == '\n') s++;
    while (*s == ' ') s++;
    *next = s;
    return cut;
}

// the rows s takes from column col
static int rows_of(const char *s, int col) {
    int n = 0;
    while (*s) {
        wrap_row(s, COLS - col, &s);
        n++;
    }
    return n;
}

static bool fits(const char *s, int nrows, int col) { return rows_of(s, col) <= nrows; }

// s on nrows rows from column col, cut at spaces and at a \n (the rows'
// first columns blank). more: words from elsewhere (the site, the card)
// that may be longer than the room: the last row ends in "..." then.
static void wrap_in(int row, int nrows, int col, uint8_t fg, const char *s, bool more) {
    const int w = COLS - col;
    const char *start = s;
    for (int r = 0; r < nrows; r++) {
        const char *next;
        const int cut = wrap_row(s, w, &next);
        if (r == nrows - 1 && *next && more) {
            const int k = cut + 3 <= w ? cut : w - 3;
            say(row + r, fg, C_BLACK, "%*s%.*s...", col, "", k, s);
            return;
        }
        say(row + r, fg, C_BLACK, "%*s%.*s", col, "", cut, s);
        s = next;
    }
    if (*s) cut_seen(row, start);
}
static void wrapat(int row, int nrows, int col, uint8_t fg, const char *s) { wrap_in(row, nrows, col, fg, s, false); }
static void wrap2(int row, uint8_t fg, const char *s) { wrapat(row, 2, 0, fg, s); }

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

static const char *const W_NO_RADIO = "This Pico has no Wi-Fi.\nYou need a Pico 2 W.";

// cvpico_words(), cut where the TV's rows read well
static const char *drive_words(int st) {
    if (st == CVPICO_NOT_RP2350) return "This drive isn't a Pico 2. We left it\nalone.";
    if (st == CVPICO_RP2040) return "This is an older Pico. Use a Pico 2 W.";
    if (st == CVPICO_LOST) return "The Pico was unplugged before the end.\nPlug it in again to go on.";
    return cvpico_words(st);
}

// a Pico 2 with no Wi-Fi chip: not a Pico 2 W
static bool no_radio(void) { return cvnet_adapter() && (cvnet_adapter_features() & CVNET_FEAT_NO_RADIO); }
// setup from a phone: Parrot Wi-Fi 0.2.0 and later
static bool has_setup(void) { return cvnet_adapter() && (cvnet_adapter_features() & CVNET_FEAT_SETUP) && !no_radio(); }
// the adapter's firmware is older than the one this app carries
static bool adapter_old(void) {
    const char *v = cvnet_adapter_version();
    return cvnet_adapter() && v[0] && vercmp(v, PW_UF2_VERSION) < 0 && !no_radio();
}

static const char *bars(int rssi) {
    return rssi >= -55 ? "****" : rssi >= -65 ? "*** " : rssi >= -75 ? "**  " : "*   ";
}

// the top row's right end
static const char *wifi_short(void) {
    static char s[40];
    if (!cvnet_adapter()) return "No adapter";
    if (no_radio()) return "Not a Pico 2 W";
    switch (wifi.state) {
    case CVNET_WIFI_ONLINE: snprintf(s, sizeof s, "%.20s %s", wifi.ssid, bars(wifi.rssi)); return s;
    case CVNET_WIFI_JOINING: return "Joining...";
    case CVNET_WIFI_OFFLINE: return "Offline";
    default: return "No Wi-Fi yet";
    }
}

// A join that failed, in nrows rows from column col: with the network's
// name if there's room (a name can be 32 characters), else without it.
static const char *join_failed(const char *ssid, uint8_t why, int nrows, int col) {
    static char s[160];
    const cvnet_job_t j = {.kind = CVNET_JOB_JOIN, .why = why};
    const char *w = cvnet_words(CVNET_E_ADAPTER, &j);
    snprintf(s, sizeof s, "Can't join %s. %s", ssid, w);
    if (!fits(s, nrows, col)) snprintf(s, sizeof s, "Can't join the network. %s", w);
    if (!fits(s, nrows, col)) snprintf(s, sizeof s, "%s", w);
    return s;
}

// the adapter's Wi-Fi in a sentence, in nrows rows
static const char *wifi_long_of(const cvnet_wifi_t *w, int nrows) {
    static char s[120];
    switch (w->state) {
    case CVNET_WIFI_ONLINE: snprintf(s, sizeof s, "Online through %s.", w->ssid); return s;
    case CVNET_WIFI_JOINING: snprintf(s, sizeof s, "Joining %s...", w->ssid); return s;
    case CVNET_WIFI_OFFLINE: return join_failed(w->ssid, w->why, nrows, 0);
    default: return "Wi-Fi isn't set up. Press 1 to pick your network.";
    }
}

static const char *wifi_long(int nrows) {
    if (!cvnet_adapter()) return "No Wi-Fi adapter. Plug it into the USB hub.";
    if (no_radio()) return W_NO_RADIO;
    return wifi_long_of(&wifi, nrows);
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
    M_WIFI, M_PASSWORD, M_JOINING,      // Wi-Fi setup on the TV
    M_SETUP,                            // Wi-Fi setup from a phone (and the TV's, a key away)
    M_PICO,                             // Parrot Wi-Fi onto a Pico in its USB bootloader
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
static int pending_key;                 // 1 or 4 pressed while the card was read: once it's read
static char note[33];

// The status line: what happened, and after it what to press (act). It has
// rows 20 and 21, and row 19 too on the screens with nothing there. What
// happened always fits two rows (test/run.sh's words checks every one);
// where the act doesn't fit as well, it's left off, as the help row
// below has its key.
static const char *status_act = "";

static void __attribute__((format(printf, 2, 3))) set_status(uint8_t fg, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status, sizeof status, fmt, ap);
    va_end(ap);
    status_ink = fg;
    status_act = "";
}

static void set_act(const char *act) { status_act = act; }

// the status as it shows with three rows, or two
static const char *status_text(int nrows) {
    static char s[sizeof status + 40];
    // (what to press goes with its status: none when the status was cleared)
    snprintf(s, sizeof s, "%s%s%s", status, status[0] && status_act[0] ? " " : "", status[0] ? status_act : "");
    if (!fits(s, nrows, 0)) snprintf(s, sizeof s, "%s", status);
    return s;
}

static void show_status(bool row19) {
    if (!fits(status, 2, 0)) cut_seen(20, status);      // (on any screen)
    const char *s = status_text(row19 ? 3 : 2);
    if (fits(s, 2, 0)) wrap2(20, status_ink, s);
    else wrapat(19, 3, 0, status_ink, s);
}

// a network's name can be 32 characters, with spaces anywhere
static void say_joined(const char *ssid) { set_status(C_LGREEN, "Joined %s. The adapter remembers it.", ssid); }
static void say_joining(const char *ssid) { set_status(C_WHITE, "Joining %s...", ssid); }
static void say_password_for(const char *ssid) { set_status(C_WHITE, "Type the password for %s.", ssid); }

// Parrot Wi-Fi 0.2.0 to 0.2.2 can't reach the Internet once its setup
// network has been up, until it restarts: each download fails with
// CONNECT ("Couldn't reach the server"). 0.2.3 fixes it, and an update
// restarts the adapter.
static bool route_bug(void) {
    return has_setup() && adapter_old() && vercmp(cvnet_adapter_version(), "0.2.3") < 0;
}

// What went wrong with the site's lists, in the status (route: an adapter
// with route_bug)
static void lists_failed_as(int r, const cvnet_job_t *j, bool route) {
    if (r == CVNET_OK) set_status(C_LRED, "%s", "The list of plugins didn't read.");
    else set_status(C_LRED, "We couldn't get the list. %s", cvnet_words(r, j));
    if (!fits(status, 2, 0)) set_status(C_LRED, "%s", cvnet_words(r, j));
    const bool connect = r == CVNET_E_ADAPTER && j && j->why == CVNET_GET_CONNECT;
    set_act(route && connect ? "Press 4 to update the adapter." : "Press 2 to try again.");
}
static void lists_failed(int r, const cvnet_job_t *j) { lists_failed_as(r, j, route_bug()); }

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

// The words under the list for an item. Those with the site's words or
// the card's names in them may be longer than the room: detail_more says
// so, and the end shows as "..." if they are.
static bool detail_more;

static void detail_of(const item_t *it, char *out, int max) {
    const card_plugin_t *cp = it->card >= 0 ? &card_plugins[it->card] : NULL;
    const reg_plugin_t *rp = it->reg >= 0 ? &reg_plugins[it->reg] : NULL;
    char path[DIR_LEN + FILE_LEN];
    detail_more = !(it->state == ST_FAILED || it->list == L_FIRMWARE || it->list == L_NEWER);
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
    detail_more = false;
    if (lrows[cursor].kind == R_ITEM) detail_of(&items[lrows[cursor].item], d, sizeof d);
    else if (mode == M_LIST) snprintf(d, sizeof d, "%s", ticked_count() ? "Press fire to download and install the ticked ones." :
                                                           "Tick what you want with fire.");
    wrap_in(18, 2, 0, C_GRAY, d, detail_more);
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
static const char *const W_FULL = "The card is full.";
static const char *const W_CLUSTERS = "The card's clusters are too small for it. Format the card with 32 KB clusters.";
static const char *const W_UNFINISHED = "An update of this one didn't finish. Press 2 to check again.";
static const char *const W_PLACED = "The file on the card doesn't match the download. Try again.";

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
    set_status(C_LRED, "%s", cvnet_words(r, j));
    set_act("Press # to go on.");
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
        fail_item(it, W_CLUSTERS);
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
    fail_item(it, r == CVNET_E_FULL ? W_FULL : r == CVNET_E_CARD || r == CVNET_E_EXISTS ? W_WRITE :
                  cvnet_words(r, NULL));
    return false;
}

static void install_done(void) {
    ins.item = -1;
    mode = M_LIST;
    if (ins.done && !ins.failed)
        set_status(C_LGREEN, ins.done == 1 ? "Done. 1 file is new on your SD card." : "Done. %d files are new on your SD card.", ins.done);
    else if (ins.done)
        set_status(C_LYELLOW, "%d done, %d didn't work.", ins.done, ins.failed);
    else
        set_status(C_LRED, "%s", "It didn't work. The list says why.");
    if (ins.self) snprintf(status + strlen(status), sizeof status - strlen(status), " The new updater starts next time.");
    if (ins.failed) set_act("Press 2 to check again.");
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
            fail_item(it, W_UNFINISHED);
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
            fail_item(it, r == CVNET_E_SHA || r == CVNET_E_SIZE ? W_MATCH : r == CVNET_E_FULL ? W_FULL :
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
        fail_item(it, r == CARD_E_FULL ? W_FULL :
                      r == CARD_E_MATCH ? W_PLACED : W_WRITE);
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
        set_status(C_LRED, "%s", wifi_long(2));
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
        lists_failed(r, NULL);
    }
}

// The lists stop coming (a key while they download): what came of them is
// dropped, and they're got again when the app next waits for them online.
static void stop_lists(void) {
    cvnet_cancel();
    reg_start();                        // (no half of a registry stays)
    nitems = 0;
    reg_ok = false;
    want_reg = true;
    mode = M_WAIT_NET;
    status[0] = 0;
    status_act = "";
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
    else wrap2(2, C_WHITE, wifi_long(2));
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
        say_joining(join_ssid);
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
            say_password_for(join_ssid);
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

// ---- Wi-Fi setup from a phone (Parrot Wi-Fi 0.2.0 and later) ------------------------------------
// The adapter's own network, its name and password on the screen and in a
// QR code; the phone's page does the rest, and the TV follows along. Setup
// stops by itself 10 seconds after the adapter is online, and here when the
// screen is left.
static struct {
    int back;                           // the mode to go back to
    bool starting, stopping, leave;     // a request out: setup's start, or its stop; leave when it ends
    bool lost;                          // the adapter went: setup again when it's back
    int err;                            // the start's result
    uint32_t online_t;                  // when setup said ONLINE (us, | 1)
    char qr_net[33], qr_pw[13];         // what the QR code says: the network
    bool qr_page;                       // or the setup page's address
} su;
static cvnet_setup_t sus;
static qr_t qr;
#define QR_COL 19                       // the words beside the code: columns 19 to 39

static void setup_start(void) {
    const int r = cvnet_setup_start();
    su.starting = r == CVNET_BUSY;
    su.err = su.starting ? 0 : r;
}

static void open_setup(int back) {
    su.back = back == M_LIST || back == M_NO_CARD ? back : M_WAIT_NET;
    su.stopping = su.leave = su.lost = false;
    su.online_t = 0;
    su.qr_net[0] = 0;
    qr.size = 0;
    mode = M_SETUP;
    status[0] = 0;
    setup_start();
}

static void leave_setup_now(void) {
    mode = su.back;
    qr.size = 0;
    status[0] = 0;
}

// 0: back. Setup's network goes.
static void leave_setup(void) {
    if (su.starting) {
        su.leave = true;                // (its stop, once the start has ended)
        return;
    }
    if (cvnet_setup(&sus) && cvnet_setup_stop() == CVNET_BUSY) {
        su.stopping = true;
        return;
    }
    leave_setup_now();
}

static void setup_step(void) {
    const bool on = cvnet_setup(&sus);
    if (su.starting || su.stopping) {
        cvnet_job_t j;
        const int r = cvnet_job(&j);
        if (r == CVNET_BUSY) return;
        if (su.stopping) {
            su.stopping = false;
            leave_setup_now();
            return;
        }
        su.starting = false;
        su.err = r;
        if (su.leave) {
            su.leave = false;
            leave_setup();
            return;
        }
    }
    if (!cvnet_adapter()) {
        su.lost = true;
        qr.size = 0;
        su.qr_net[0] = 0;
        return;
    }
    if (su.lost) {
        su.lost = false;
        setup_start();
        return;
    }
    // The code: the network to join, then, once a phone is on it, the
    // setup page's address. An iPhone that joined from its camera doesn't
    // open the page by itself (iOS shows it once Settings > Wi-Fi is
    // opened), and its camera is still pointing here.
    const bool page = on && sus.phase == CVNET_SETUP_PHONE && sus.page[0];
    if (on && sus.network[0] &&
        (page != su.qr_page || strcmp(su.qr_net, sus.network) || strcmp(su.qr_pw, sus.password))) {
        char t[96];
        const int n = page ? snprintf(t, sizeof t, "http://%s/", sus.page)
                           : qr_wifi_text(t, sizeof t, sus.network, sus.password);
        if (n < 0 || n >= (int)sizeof t || !qr_make(&qr, (const uint8_t *)t, n)) qr.size = 0;
        snprintf(su.qr_net, sizeof su.qr_net, "%s", sus.network);
        snprintf(su.qr_pw, sizeof su.qr_pw, "%s", sus.password);
        su.qr_page = page;
    }
    if (sus.phase == CVNET_SETUP_ONLINE) {      // a moment to see it, then on
        if (!su.online_t) {
            su.online_t = time_us_32() | 1;
        } else if (time_us_32() - su.online_t > 3000000u) {
            leave_setup_now();
            if (!reg_ok) want_reg = true;
            say_joined(sus.ssid);
        }
    }
}

static void su_event(const ev_t *e) {
    if (su.stopping) return;
    if (e->kind == EV_KEY && e->key == 1) {
        open_wifi();                    // the TV's way; 0 there comes back here
    } else if (e->kind == EV_KEY && e->key == 2 && !su.starting && cvnet_adapter() && !cvnet_setup(&sus)) {
        setup_start();
    } else if ((e->kind == EV_KEY && e->key == 0) || e->kind == EV_ESC) {
        leave_setup();
    }
}

// (as the adapter has it: the tests try every phase)
static void show_setup_of(bool adapter, bool radio, bool on, const cvnet_setup_t *u) {
    char s[160];
    say(1, C_LYELLOW, C_BLACK, "Wi-Fi setup");
    blank(2, 19);
    if (!adapter) {
        wrap2(3, C_WHITE, "No Wi-Fi adapter. Plug it into the USB hub.");
    } else if (!radio || su.err == CVNET_E_NO_RADIO) {
        wrap2(3, C_LRED, W_NO_RADIO);
    } else if (su.err) {
        snprintf(s, sizeof s, "%s Press 2 to try again.", cvnet_words(su.err, NULL));
        wrapat(3, 3, 0, C_LRED, s);
    } else if (su.starting || (on && !u->network[0])) {
        say(3, C_WHITE, C_BLACK, "Starting the setup network...");
    } else if (!on) {
        wrap2(3, C_WHITE, "Setup has stopped. Press 2 to start it again.");
    } else if (u->phase == CVNET_SETUP_PHONE && su.qr_page && qr.size) {
        // a phone is on the network, the page isn't open on it yet
        wrapat(3, 1, QR_COL, C_WHITE, "With your phone:");
        wrapat(5, 3, QR_COL, C_WHITE, "Scan the code again to open the setup page.");
        snprintf(s, sizeof s, "If the page doesn't open, tap %s in your phone's Wi-Fi settings.", u->network);
        wrapat(9, 5, QR_COL, C_LYELLOW, s);
        snprintf(s, sizeof s, "Or open %s in its browser.", u->page);
        wrapat(14, 3, QR_COL, C_WHITE, s);
    } else {
        wrapat(3, 1, QR_COL, C_WHITE, "With your phone:");
        wrapat(5, 3, QR_COL, C_WHITE, "Scan the code with the camera, or join this network:");
        wrapat(9, 1, QR_COL, C_LYELLOW, u->network);
        wrapat(10, 1, QR_COL, C_WHITE, "Its password:");
        wrapat(11, 1, QR_COL, C_LYELLOW, u->password);
        switch (u->phase) {
        case CVNET_SETUP_PHONE:
            snprintf(s, sizeof s, "A phone is on it. If no page opens, tap %s in its Wi-Fi settings.", u->network);
            break;
        case CVNET_SETUP_PAGE: snprintf(s, sizeof s, "Pick your network on the phone and type its password there."); break;
        case CVNET_SETUP_JOINING: snprintf(s, sizeof s, "Joining %s...", u->ssid); break;
        case CVNET_SETUP_ONLINE: snprintf(s, sizeof s, "Online through %s.", u->ssid); break;
        case CVNET_SETUP_FAILED: snprintf(s, sizeof s, "%s", join_failed(u->ssid, u->why, 4, QR_COL)); break;
        default: snprintf(s, sizeof s, "Then the setup page opens, or this code changes to open it."); break;
        }
        wrapat(13, 4, QR_COL, u->phase == CVNET_SETUP_ONLINE ? C_LGREEN : u->phase == CVNET_SETUP_FAILED ? C_LRED : C_WHITE, s);
    }
    if (adapter && radio) wrap2(17, C_WHITE, "Or press 1 to pick your network here, with the stick or a USB keyboard.");
}

static void show_setup(void) {
    const bool on = cvnet_setup(&sus);
    show_setup_of(cvnet_adapter(), !no_radio(), on, &sus);
}

// the QR code, black on white with its quiet zone of 4, beside the words
static void draw_qr(canvas_t *c) {
    const int px = (qr.size + 8) * 3 <= 111 ? 3 : 2;
    const int x0 = 8, y0 = 24;
    canvas_fill(c, x0, y0, (qr.size + 8) * px, (qr.size + 8) * px, C_WHITE);
    for (int y = 0; y < qr.size; y++)
        for (int x = 0; x < qr.size;) {
            if (!qr_dark(&qr, x, y)) {
                x++;
                continue;
            }
            int run = 1;                // a row's dark run in one go
            while (x + run < qr.size && qr_dark(&qr, x + run, y)) run++;
            canvas_fill(c, x0 + (4 + x) * px, y0 + (4 + y) * px, run * px, px, C_BLACK);
            x += run;
        }
}

// ---- a Pico in its USB bootloader: Parrot Wi-Fi onto it ---------------------------------------
// The firmware is the last PW_UF2_BLOCKS sectors of this app's own .CVP on
// the card (pico/uf2.py). It is checked against its SHA-256 before anything
// is written, and again as it goes: the last block, the one that makes the
// Pico restart, isn't sent unless it all matches, so a Pico given a bad
// copy stays in its bootloader. cvpico.c writes only to a Pico 2's
// bootloader (cvpico.h). Only the image's own blocks go (uf2pick.h): none
// for the last 4 KB of flash, where the adapter keeps its saved network.
enum {
    PK_ASK,                             // a Pico in its bootloader: set it up?
    PK_UPDATE_ASK,                      // the adapter is older than ours: update it?
    PK_CHECK,                           // reading our copy of the firmware, checking it
    PK_BOOTSEL,                         // the adapter asked to restart in its bootloader
    PK_BUTTON,                          // waiting for it to be restarted with its button
    PK_FIND,                            // waiting for the bootloader (plugged in again)
    PK_WRITE,                           // writing
    PK_RESTART,                         // written: waiting for the adapter's hello
    PK_END,                             // what happened
};
static const uint8_t pw_sha[32] = PW_UF2_SHA256;
static const char *const W_DAMAGED = "The Wi-Fi firmware in UPDATES.CVP on the card is damaged. Copy Online Updater to the card again.";
static struct {
    int phase, back;
    bool update;                        // an adapter's update: no question when its bootloader comes
    bool declined;                      // "no" to this bootloader: not asked again until it goes
    bool lost;                          // the Pico was pulled out while it was written
    int said;                           // the cvpico state last said on the status line
    int self;                           // card_plugins[]: the .CVP read, -1 none
    uint32_t first;                     // the firmware's first sector in it
    uint32_t at;                        // sectors checked; while writing, the next block sent
    uint32_t file;                      // while writing: the next sector of the file
    uint32_t send;                      // the blocks that go to the Pico (uf2pick.h): the rest are left out
    uf2_set_t set;                      // (while checking: those blocks are a whole image)
    bool odd;                           // (while checking: a sector that isn't a UF2 block)
    bool sha_bad;
    uint32_t t;                         // when the phase started (us)
    sha256_t sha;
    char was[17];                       // the adapter's version before
    char end[160];                      // PK_END: what happened
    uint8_t end_ink;
    bool retry;                         // PK_END: fire tries again
} pk = {.self = -1};

static void pk_phase(int phase) {
    pk.phase = phase;
    pk.t = time_us_32();
}

static uint32_t pk_ms(void) { return (time_us_32() - pk.t) / 1000; }

static void pk_end(uint8_t ink, const char *words, bool retry) {
    pk_phase(PK_END);
    if (snprintf(pk.end, sizeof pk.end, "%s", words) >= (int)sizeof pk.end) cut_seen(3, words);
    pk.end_ink = ink;
    pk.retry = retry;
}

static void pk_still(const char *version) {
    char w[120];
    snprintf(w, sizeof w, "The adapter still has Parrot Wi-Fi %s. Press fire to try again.", version);
    pk_end(C_LRED, w, true);
}

static void open_pico(int phase, bool update) {
    pk.back = mode == M_LIST || mode == M_NO_CARD ? mode : M_WAIT_NET;
    pk.update = update;
    pk.lost = false;
    snprintf(pk.was, sizeof pk.was, "%s", cvnet_adapter_version());
    mode = M_PICO;
    status[0] = 0;
    pk_phase(phase);
}

static void close_pico(void) {
    const int s = cvpico_state();
    if (s == CVPICO_DONE || s == CVPICO_LOST || s == CVPICO_FAILED) cvpico_again();
    mode = pk.back;
    status[0] = 0;
}

// the next copy of this app on the card with the firmware at its end, from card_plugins[from]
static bool self_next(int from) {
    for (int i = from; i < card_n; i++) {
        const card_plugin_t *cp = &card_plugins[i];
        if (cp->h.code != CVP_OK || strcmp(cp->h.id, SELF_ID) || cp->size < PW_UF2_SIZE + 512 || (cp->size - PW_UF2_SIZE) % 512)
            continue;
        uint32_t size = 0;
        if (!card_ro_open(card_dirs[cp->dir], cp->file, &size) || size != cp->size) continue;
        pk.self = i;
        pk.first = (size - PW_UF2_SIZE) / 512;
        pk.at = 0;
        sha256_start(&pk.sha);
        uf2_set_start(&pk.set);
        pk.odd = false;
        return true;
    }
    pk.self = -1;
    return false;
}

// the file's next sector, into the SHA-256 as it goes: false if it didn't read
static bool next_sector(uint8_t *b) {
    if (pk.file >= PW_UF2_BLOCKS || !card_ro_read(pk.first + pk.file, b)) return false;
    pk.file++;
    sha256_add(&pk.sha, b, 512);
    return true;
}

// The firmware's blocks for cvpico_write(), checked as they go: only those
// uf2_pick() sends (block k of the k sent), never one for the saved
// network's flash. The last isn't given (and the Pico doesn't restart)
// unless the whole file, left-out blocks too, is ours.
static bool uf2_reader(void *ctx, uint32_t first, uint32_t count, uint8_t *buf) {
    (void)ctx;
    static uint8_t b[512];
    if (first == 0) {
        sha256_start(&pk.sha);
        pk.at = pk.file = 0;
        pk.sha_bad = false;
    }
    if (first != pk.at || pk.self < 0) return false;
    for (uint32_t k = 0; k < count;) {
        if (!next_sector(b)) return false;
        const int p = uf2_pick(b);
        if (p == UF2_BAD) return false;
        if (p == UF2_SEND) memcpy(buf + 512 * k++, b, 512);
    }
    pk.at = first + count;
    if (pk.at == pk.send) {
        while (pk.file < PW_UF2_BLOCKS)         // the rest of the file
            if (!next_sector(b) || uf2_pick(b) == UF2_SEND) return false;
        uint8_t h[32];
        sha256_end(&pk.sha, h);
        if (memcmp(h, pw_sha, 32)) {
            pk.sha_bad = true;
            return false;
        }
    }
    return true;
}

static void pico_write_or_find(void) {
    if (cvpico_state() == CVPICO_READY) {
        cvpico_write(pk.send, uf2_reader, NULL);
        pk_phase(PK_WRITE);
    } else {
        pk_phase(PK_FIND);
    }
}

// the firmware checked: the adapter to its bootloader, or straight on
static void pico_go(void) {
    if (pk.update && cvnet_adapter()) {
        if ((cvnet_adapter_features() & CVNET_FEAT_BOOTSEL) && cvnet_bootsel() == CVNET_BUSY) pk_phase(PK_BOOTSEL);
        else pk_phase(PK_BUTTON);       // (Parrot Wi-Fi 0.1.0: its button)
        return;
    }
    pico_write_or_find();
}

static void pico_yes(void) {
    pk.lost = false;
    if (ins.self) {
        pk_end(C_LYELLOW, "Online Updater was just updated. Start it again from the menu first.", false);
    } else if (!self_next(0)) {
        pk_end(C_LRED, card_n ? "We can't find Online Updater's own file on the card. Copy UPDATES.CVP to the card again." :
                                "Put the SD card with Online Updater on it back in the cart first.", false);
    } else {
        pk_phase(PK_CHECK);
    }
}

static void pico_step(void) {
    const int s = cvpico_state();
    switch (pk.phase) {
    case PK_CHECK: {
        static uint8_t b[512];
        for (int k = 0; k < 16 && pk.at < PW_UF2_BLOCKS; k++) {
            if (!card_ro_read(pk.first + pk.at, b)) {
                pk.at = UINT32_MAX;
                break;
            }
            sha256_add(&pk.sha, b, 512);
            const int p = uf2_pick(b);
            if (p == UF2_SEND) uf2_set_add(&pk.set, b);
            if (p == UF2_BAD) pk.odd = true;
            pk.at++;
        }
        if (pk.at < PW_UF2_BLOCKS) break;
        uint8_t h[32] = {0};
        if (pk.at == PW_UF2_BLOCKS) sha256_end(&pk.sha, h);
        pk.send = pk.set.n;
        if (pk.at != PW_UF2_BLOCKS || memcmp(h, pw_sha, 32) || pk.odd || !uf2_set_whole(&pk.set)) {
            if (!self_next(pk.self + 1)) pk_end(C_LRED, W_DAMAGED, false);
            break;                      // (another copy: checked next)
        }
        pico_go();
        break;
    }
    case PK_BOOTSEL:
        cvnet_job(NULL);                // (its answer; then it leaves the hub)
        if (s == CVPICO_READY) pico_write_or_find();
        else if (pk_ms() > 15000) pk_phase(PK_BUTTON);
        break;
    case PK_BUTTON:
    case PK_FIND:
        if (s == CVPICO_READY) pico_write_or_find();
        break;
    case PK_WRITE:
        if (s == CVPICO_DONE) {
            cvpico_again();
            pk_phase(PK_RESTART);
        } else if (s == CVPICO_LOST) {
            cvpico_again();
            pk.lost = true;
            pk_phase(PK_FIND);
        } else if (s == CVPICO_FAILED) {
            cvpico_again();
            pk_end(C_LRED, pk.sha_bad ? W_DAMAGED : drive_words(CVPICO_FAILED), !pk.sha_bad);
        } else if (s != CVPICO_WRITING) {
            pk_phase(PK_FIND);
        }
        break;
    case PK_RESTART:
        if (cvnet_adapter()) {
            if (no_radio()) {
                pk_end(C_LRED, W_NO_RADIO, false);
            } else if (vercmp(cvnet_adapter_version(), PW_UF2_VERSION) < 0) {
                pk_still(cvnet_adapter_version());
            } else {
                if (!pk.update) asked_wifi = false;     // a new adapter: its Wi-Fi setup comes up
                mode = pk.back;
                if (!reg_ok) want_reg = true;           // (the list, once it's online)
                set_status(C_LGREEN, "The adapter has Parrot Wi-Fi %s now.", cvnet_adapter_version());
            }
        } else if (s == CVPICO_READY && pk_ms() > 3000) {
            pk_end(C_LRED, "The Pico didn't start Parrot Wi-Fi. Press fire to try again.", true);
        } else if (pk_ms() > 20000) {
            pk_end(C_LRED, "The Pico didn't start as a Wi-Fi adapter. Unplug it and plug it in again.", false);
        }
        break;
    }
}

static void pico_event(const ev_t *e) {
    const bool fire = e->kind == EV_FIRE || e->kind == EV_ENTER;
    const bool no = (e->kind == EV_KEY && e->key == 0) || e->kind == EV_ESC;
    switch (pk.phase) {
    case PK_ASK:
    case PK_UPDATE_ASK:
        if (fire) pico_yes();
        else if (no) {
            if (pk.phase == PK_ASK) pk.declined = true;
            close_pico();
        }
        break;
    case PK_BUTTON:
    case PK_FIND:
        if (no) close_pico();
        break;
    case PK_END:
        if (fire && pk.retry) pico_yes();
        else if (fire || no) close_pico();
        break;
    }
}

// a bootloader on the hub, seen from the app's main screens
static void pico_watch(void) {
    const int s = cvpico_state();
    if (s == CVPICO_NONE) {
        pk.declined = false;
        pk.said = CVPICO_NONE;
    } else if (s == CVPICO_READY) {
        if (!pk.declined) open_pico(PK_ASK, false);
    } else if ((s == CVPICO_NOT_RP2350 || s == CVPICO_RP2040) && pk.said != s) {
        pk.said = s;
        set_status(C_LRED, "%s", drive_words(s));
    } else if (s == CVPICO_DONE || s == CVPICO_LOST || s == CVPICO_FAILED) {
        cvpico_again();
    }
}

static void show_pico(void) {
    char s[160];
    say(1, C_LYELLOW, C_BLACK, "%s", pk.update ? "Update the Wi-Fi adapter" : "Set up a Wi-Fi adapter");
    blank(2, 19);
    const int st = cvpico_state();
    switch (pk.phase) {
    case PK_ASK:
        wrapat(3, 2, 0, C_WHITE, "A Raspberry Pi Pico is plugged in, ready for new firmware.");
        wrapat(6, 2, 0, C_LYELLOW, "Set up this Pico as your Wi-Fi adapter?");
        snprintf(s, sizeof s, "It gets Parrot Wi-Fi %s from the SD card, in under a minute. For Wi-Fi it must be a Pico 2 W.",
                 PW_UF2_VERSION);
        wrapat(9, 3, 0, C_GRAY, s);
        break;
    case PK_UPDATE_ASK:
        snprintf(s, sizeof s, "Your adapter has Parrot Wi-Fi %s.\nThe newest here is %s.", pk.was, PW_UF2_VERSION);
        wrapat(3, 2, 0, C_WHITE, s);
        wrapat(6, 1, 0, C_LYELLOW, "Update it now?");
        wrapat(9, 2, 0, C_GRAY, "It keeps your Wi-Fi network. Leave it plugged in until it's done.");
        break;
    case PK_CHECK:
        say(3, C_WHITE, C_BLACK, "Checking the firmware... %u%%",
            (unsigned)(100u * (pk.at < PW_UF2_BLOCKS ? pk.at : PW_UF2_BLOCKS) / PW_UF2_BLOCKS));
        break;
    case PK_BOOTSEL:
        wrapat(3, 2, 0, C_WHITE, "The adapter is restarting, ready for new firmware...");
        break;
    case PK_BUTTON:
        wrapat(3, 1, 0, C_WHITE, "Unplug the Wi-Fi adapter from the hub.");
        wrapat(5, 2, 0, C_WHITE, "Hold the button on the Pico while you plug it back in. Then let go.");
        if (st == CVPICO_NOT_RP2350 || st == CVPICO_RP2040) wrapat(9, 2, 0, C_LRED, drive_words(st));
        break;
    case PK_FIND:
        wrapat(3, 2, 0, pk.lost ? C_LYELLOW : C_WHITE,
               pk.lost ? drive_words(CVPICO_LOST) : "Plug the Pico into the hub with its button held down, then let go.");
        if (st == CVPICO_NOT_RP2350 || st == CVPICO_RP2040) wrapat(6, 2, 0, C_LRED, drive_words(st));
        break;
    case PK_WRITE:
        snprintf(s, sizeof s, "Writing Parrot Wi-Fi %s... %u%%", PW_UF2_VERSION,
                 (unsigned)(pk.send ? 100u * cvpico_written() / pk.send : 0));
        wrapat(3, 2, 0, C_WHITE, s);
        wrapat(6, 1, 0, C_GRAY, "Leave it plugged in until it's done.");
        break;
    case PK_RESTART:
        wrapat(3, 2, 0, C_LGREEN, "Done. The Pico is restarting...");
        break;
    case PK_END:
        wrapat(3, 4, 0, pk.end_ink, pk.end);
        break;
    }
}

// the progress bar, while writing
static void draw_bar(canvas_t *c) {
    const int w = pk.send ? (int)(240u * cvpico_written() / pk.send) : 0;
    canvas_fill(c, 8, 8 * 9 + 1, 240, 6, C_GRAY);
    if (w) canvas_fill(c, 8, 8 * 9 + 1, w, 6, C_LGREEN);
}

// ---- the USB page: key 9 from anywhere but the password (not in the help lines) -------------------
// What the cart's USB host has, for finding out why an adapter or a Pico
// isn't seen: each device with an address (red: not set up yet, so TinyUSB
// enumerates nothing else till it is), the drives set up and left alone,
// the adapter's serial port and HELLO, the Pico's state.
static bool usbpage;

static const char *pico_state_name(int s) {
    static const char *const names[] = {"none", "checking", "ready", "not an RP2350", "RP2040",
                                        "writing", "done", "lost", "failed"};
    return s >= 0 && s < (int)(sizeof names / sizeof names[0]) ? names[s] : "?";
}

static void show_usb(void) {
    blank(1, 21);
    say(1, C_LYELLOW, C_BLACK, "USB devices");
    say(2, C_GRAY, C_BLACK, "Addr VID:PID    Hub Port  Set up");
    enum { DEVS = 11 };
    cvpico_usbdev_t d[DEVS];
    cvpico_usbinfo_t info;
    const int n = cvpico_usb_list(d, DEVS, &info);
    if (!n) say(3, C_LRED, C_BLACK, " none (no hub, or nothing set up yet)");
    for (int i = 0; i < n; i++)
        say(3 + i, d[i].mounted ? C_WHITE : C_LRED, C_BLACK, " %2u  %04X:%04X  %2u   %2u   %s", d[i].daddr, d[i].vid,
            d[i].pid, d[i].hub, d[i].port, d[i].mounted ? "yes" : "NO");
    say(14, C_WHITE, C_BLACK, "Drives: %lu set up, %lu gone", (unsigned long)info.msc_mounts,
        (unsigned long)info.msc_umounts);
    if (info.msc_refused)
        say(15, C_WHITE, C_BLACK, "Left alone: %lu, last %04X:%04X", (unsigned long)info.msc_refused, info.refused_vid,
            info.refused_pid);
    else
        say(15, C_WHITE, C_BLACK, "Left alone: none");
    cvnet_link_t l;
    cvnet_link(&l);
    static const char *const states[] = {"none", "asking", "answered", "no answer"};
    say(16, C_WHITE, C_BLACK, "Adapter: %s, HELLO %u%s", states[l.state & 3], l.hello_tries,
        l.hello_v1 ? ", protocol 1" : "");
    say(17, C_WHITE, C_BLACK, "Its port: came %u, went %u, now %lu", l.mounts, l.umounts, (unsigned long)l.port);
    if (cvnet_adapter())
        say(18, C_WHITE, C_BLACK, "Parrot Wi-Fi %s, protocol %d, 0x%04X", cvnet_adapter_version(), cvnet_adapter_protocol(),
            cvnet_adapter_features());
    say(19, C_WHITE, C_BLACK, "Pico: %s   USB task: %lu us", pico_state_name(cvpico_state()),
        (unsigned long)cvusb_task_max_us());
}

// ---- the screen, as the mode has it -----------------------------------------------------------------
static void show(void) {
    if (usbpage) {
        show_usb();
        show_status(false);
        say(22, C_GRAY, C_BLACK, "%s", "9: back");
        return;
    }
    if (mode == M_WIFI || mode == M_JOINING) {
        show_wifi();
    } else if (mode == M_PASSWORD) {
        show_password();
    } else if (mode == M_SETUP) {
        show_setup();
    } else if (mode == M_PICO) {
        show_pico();
    } else {
        const char *w = wifi_short();
        say(1, C_LYELLOW, C_BLACK, "%-*s%s", COLS - (int)strlen(w), NAME, w);
        char offer[COLS + 1] = "";
        if (adapter_old()) snprintf(offer, sizeof offer, "4: update the Wi-Fi adapter to %s", PW_UF2_VERSION);
        if (mode == M_LIST || mode == M_INSTALL) {
            show_list();
            if (mode == M_LIST && offer[0]) say(17, C_LYELLOW, C_BLACK, "%s", offer);
        } else {
            blank(2, 19);
            if (mode == M_NO_CARD) {
                wrapat(3, 3, 0, C_LRED, card_why);
            } else if (mode == M_SCAN || mode == M_RECOVER) {
                say(3, C_WHITE, C_BLACK, "%s", "Reading the SD card...");
            } else {
                show_found(3);
                wrapat(5, 3, 0, C_WHITE, wifi_long(3));
                if (!cvnet_adapter())
                    wrapat(8, 3, 0, C_GRAY, "The adapter is a Raspberry Pi Pico 2 W, in a USB hub with power. Plug in a new one and we'll set it up.");
                if (offer[0]) say(11, C_LYELLOW, C_BLACK, "%s", offer);
            }
        }
    }
    // (row 19 is the list's, and the Wi-Fi screen's, and free on the others)
    show_status(!(mode == M_LIST || mode == M_INSTALL || mode == M_WIFI || mode == M_JOINING));
    const char *help = mode == M_LIST ? "#: update  1: Wi-Fi  2: check again" :
                       mode == M_INSTALL ? "" :
                       mode == M_WIFI ? "Fire: join  2: again  3: forget  0: back" :
                       mode == M_PASSWORD ? "Fire: type  *: delete  #: join  0: back" :
                       mode == M_JOINING ? "" :
                       mode == M_SETUP ? (cvnet_adapter() && !su.starting && !cvnet_setup(&sus) ? "1: pick it here  2: again  0: back" :
                                          "1: pick it here  0: back") :
                       mode == M_PICO ? (pk.phase == PK_ASK || pk.phase == PK_UPDATE_ASK ? "Fire: yes  0: no" :
                                         pk.phase == PK_BUTTON || pk.phase == PK_FIND ? "0: stop" :
                                         pk.phase == PK_END ? (pk.retry ? "Fire: try again  0: back" : "Fire: back") : "") :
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
    if (usbpage) {                      // (the mode goes on underneath)
        if ((e.kind == EV_KEY && (e.key == 9 || e.key == 0)) || e.kind == EV_ESC) usbpage = false;
        return;
    }
    if (e.kind == EV_KEY && e.key == 9) {
        usbpage = true;
        return;
    }
    if (mode == M_WIFI) {
        wifi_event(&e);
        return;
    }
    if (mode == M_SETUP) {
        su_event(&e);
        return;
    }
    if (mode == M_PICO) {
        pico_event(&e);
        return;
    }
    // 1, 2 and 4 are on the screen while the site's lists download: they
    // stop the download and go at once. While the card is read (and a cut
    // update finished, which writes to it), 1 and 4 wait for the end, and 2
    // is what's going on already.
    const bool go = e.kind == EV_KEY && (e.key == 1 || e.key == 2 || (e.key == 4 && adapter_old()));
    if (mode == M_GET_REG || mode == M_GET_FW) {
        if (!go) return;
        stop_lists();
    }
    if (mode == M_SCAN || mode == M_RECOVER) {
        if (go && e.key != 2) pending_key = e.key;
        return;
    }
    if (mode == M_JOINING || mode == M_INSTALL) return;
    if (e.kind == EV_KEY && e.key == 1) {
        if (has_setup()) open_setup(mode);
        else open_wifi();
        return;
    }
    if (e.kind == EV_KEY && e.key == 4 && adapter_old()) {
        open_pico(PK_UPDATE_ASK, true);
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
    if (mode == M_NO_CARD || mode == M_WAIT_NET || mode == M_LIST) pico_watch();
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
        if (pending_key) {
            const ev_t e = {EV_KEY, pending_key};
            pending_key = 0;
            event(e);
        }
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
        if (cvnet_adapter() && wifi.state == CVNET_WIFI_NONE && !asked_wifi && !no_radio()) {
            asked_wifi = true;          // no network saved yet: the Wi-Fi screen, once
            if (has_setup()) open_setup(M_WAIT_NET);
            else open_wifi();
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
            lists_failed(r, &j);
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
    case M_SETUP:
        setup_step();
        break;
    case M_PICO:
        pico_step();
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
            say_joined(join_ssid);
            const int b = back_to == M_SETUP ? su.back : back_to;     // (setup's network stops by itself)
            mode = b == M_LIST || b == M_NO_CARD ? b : M_WAIT_NET;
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
    if (!usbpage && mode == M_SETUP && qr.size) draw_qr(c);
    if (!usbpage && mode == M_PICO && pk.phase == PK_WRITE) draw_bar(c);
}

#ifdef UPDATES_WORDS
// test/run.sh's words: every text that's put together from parts (the
// adapter's words, a network's name, counts, versions) tried with the
// longest and most awkward parts, against the room it has. A network's
// name is up to 32 characters, with a space anywhere or none. The texts
// that never change are checked wherever the e2e runs show them (a "CUT"
// line fails a run).
static int words_n, words_bad;

static void need(bool ok, const char *what, const char *s) {
    words_n++;
    if (!ok) {
        words_bad++;
        printf("TOO LONG (%s): %s\n", what, s);
    }
}

// the status: what happened in two rows, with what to press in three
static void need_status(const char *what) {
    need(fits(status, 2, 0), what, status);
    need(fits(status_text(3), 3, 0) && !strcmp(status_text(3), status_text(99)), what, status_text(99));
}

static int ssid_k;
static bool next_ssid(char *s) {        // 32 W's; with one space anywhere; with two; and short ones
    const int k = ssid_k++;
    memset(s, 'W', 32);
    s[32] = 0;
    if (k == 0) return true;
    if (k <= 31) { s[k] = ' '; return true; }
    int n = k - 32;
    for (int p = 1; p < 31; p++)
        for (int q = p + 2; q < 32; q++)
            if (n-- == 0) { s[p] = s[q] = ' '; return true; }
    static const char *const shorter[] = {"A", "Home", "Linksys 2.4 GHz", "The Network With A Long Name"};
    for (int i = 0; i < 4; i++)
        if (n-- == 0) { snprintf(s, 33, "%s", shorter[i]); return true; }
    return false;
}

static int words_test(void) {
    char ssid[33];
    // the adapter's own words, alone
    static const uint8_t kinds[] = {CVNET_JOB_NONE, CVNET_JOB_SCAN, CVNET_JOB_JOIN, CVNET_JOB_FORGET, CVNET_JOB_GET,
                                    CVNET_JOB_FILE, CVNET_JOB_SETUP, CVNET_JOB_SETUP_STOP, CVNET_JOB_BOOTSEL};
    for (int r = -24; r <= 1; r++)
        for (size_t k = 0; k < sizeof kinds; k++)
            for (int why = 0; why < 256; why++) {
                const cvnet_job_t j = {.kind = kinds[k], .why = (uint8_t)why};
                need(fits(cvnet_words(r, &j), 2, 0), "cvnet_words", cvnet_words(r, &j));
                lists_failed(r, &j);
                need_status("the lists");
                lists_failed_as(r, &j, true);
                need_status("the lists, from an adapter older than 0.2.3");
                stop_install(r, &j);
                need_status("an install stopped");
                set_status(C_LRED, "%s", cvnet_words(r, &j));      // (the Wi-Fi screen's)
                need_status("Wi-Fi");
                su.err = r;                                         // setup's start
                show_setup_of(true, true, false, &sus);
            }
    lists_failed(CVNET_OK, NULL);
    need_status("the lists");
    // what an install did
    static const int counts[] = {0, 1, 2, 9, 10, 99, 100, 999};
    for (int a = 0; a < 8; a++)
        for (int b = 0; b < 8; b++)
            for (int self = 0; self < 2; self++) {
                ins.done = counts[a];
                ins.failed = counts[b];
                ins.self = self;
                install_done();
                need_status("an install's end");
            }
    ins.done = ins.failed = 0;
    ins.self = false;
    // the Wi-Fi, a network's name in it
    su.err = 0;
    ssid_k = 0;
    while (next_ssid(ssid)) {
        say_joined(ssid);
        need_status("joined");
        say_joining(ssid);
        need_status("joining");
        say_password_for(ssid);
        need_status("password");
        for (int st = 0; st < 4; st++)
            for (int why = 0; why < (st == CVNET_WIFI_OFFLINE ? 256 : 1); why++) {
                cvnet_wifi_t w = {.state = (uint8_t)st, .why = (uint8_t)why};
                snprintf(w.ssid, sizeof w.ssid, "%s", ssid);
                for (int n = 2; n <= 3; n++) need(fits(wifi_long_of(&w, n), n, 0), "wifi_long", wifi_long_of(&w, n));
                wifi = w;
                set_status(C_LRED, "%s", wifi_long_of(&w, 2));     // (start_install's)
                need_status("not online");
            }
        for (int ph = 0; ph <= CVNET_SETUP_FAILED; ph++)
            for (int why = 0; why < (ph == CVNET_SETUP_FAILED ? 256 : 1); why++)
                for (int page = 0; page < 2; page++) {
                    cvnet_setup_t u = {.phase = (uint8_t)ph, .why = (uint8_t)why};
                    snprintf(u.network, sizeof u.network, "ParrotCart-WWWW");
                    snprintf(u.password, sizeof u.password, "wwwwwwww");
                    snprintf(u.page, sizeof u.page, "192.168.4.1");
                    snprintf(u.ssid, sizeof u.ssid, "%s", ssid);
                    su.qr_page = page;
                    qr.size = 21;
                    show_setup_of(true, true, true, &u);
                }
    }
    memset(&wifi, 0, sizeof wifi);
    qr.size = 0;
    su.qr_page = false;
    show_setup_of(false, true, false, &sus);
    show_setup_of(true, false, false, &sus);
    // the Pico's drive, the firmware's versions
    for (int st = 0; st <= CVPICO_FAILED; st++) {
        set_status(C_LRED, "%s", drive_words(st));
        need_status("a drive");
        pk_end(C_LRED, drive_words(st), true);
        need(fits(pk.end, 4, 0), "the Pico's end", pk.end);
    }
    pk_still("0.123456789.1234");
    need(fits(pk.end, 4, 0), "the Pico's end", pk.end);
    set_status(C_LGREEN, "The adapter has Parrot Wi-Fi %s now.", "0.123456789.1234");
    need_status("the adapter's new version");
    // an item's words under the list
    static const char *const *const whys[] = {&W_WRITE, &W_MATCH, &W_FULL, &W_CLUSTERS, &W_UNFINISHED, &W_PLACED};
    for (size_t i = 0; i < sizeof whys / sizeof whys[0]; i++) need(fits(*whys[i], 2, 0), "an item", *whys[i]);
    snprintf(card_firmware, sizeof card_firmware, "1.26-fujitest2xx");
    snprintf(reg_fw.version, sizeof reg_fw.version, "1.26-fujitest2xx");
    snprintf(reg_plugins[0].version, sizeof reg_plugins[0].version, "0.123456789.1234");
    for (int list = L_FIRMWARE; list <= L_NEWER; list += L_NEWER - L_FIRMWARE)
        for (int f = FW_NONE; f <= FW_UNKNOWN; f++)
            for (int done = 0; done < 2; done++) {
                const item_t it = {.list = (uint8_t)list, .card = -1, .reg = 0, .state = (uint8_t)(done ? ST_DONE : ST_NONE)};
                char d[200];
                fw_state = f;
                detail_of(&it, d, sizeof d);
                need(fits(d, 2, 0), "an item", d);
            }
    printf("words: %d texts tried, %d too long; %u cut on the screen\n", words_n, words_bad, cuts);
    return words_bad || cuts ? 1 : 0;
}
#endif

int main(void) {
    static const cvk_config_t cfg = {rom_image, addr_line, data_bit, handoff_bin, HANDOFF_BIN_LEN};
    cvk_start(&cfg);
    cvs_init(&screen);
    cvin_init(&in);
    cvk_note(NAME);
    blank(0, ROWS - 1);
#ifdef UPDATES_WORDS
    exit(words_test());
#endif
    cvusb_start();              // a host: the Wi-Fi adapter, a Pico's bootloader and a keyboard, on the hub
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
        cvpico_poll();          // a Pico's bootloader on the hub, and the firmware's blocks to it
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
        const bool busy = mode == M_SCAN || mode == M_RECOVER || mode == M_INSTALL ||
                          (mode == M_PICO && (pk.phase == PK_CHECK || pk.phase == PK_WRITE));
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
