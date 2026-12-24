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
#include "ui.h"

#define NAME "Online Updater"
#define VERSION "0.3.0"                 // (CMakeLists.txt checks it against its own)
#ifndef SITE                            // (the tests point it at a copy of the site)
#define SITE "https://plasticbugs.github.io/parrot-cart-plugins/"
#endif
#define REG_URL SITE "registry.json"
#define FW_URL  SITE "firmware.json"
#define SELF_ID "parrotcart.updates"

// ---- words on the screen ----------------------------------------------------------------------
// The pages are drawn with ui.h's pieces. A row across the screen is 40 of
// the small letters. Words that don't fit the room they have are counted
// (ui_cuts), and the tests fail on any (test/run.sh's words, and test/e2e
// reads "CUT" lines).
#define COLS 40
#define LEFT 8                          // the screen's own left edge
static uint32_t now_us;                 // this step's time, for what moves by itself
static unsigned beat(void) { return now_us / 250000; }

static bool fits(const char *s, int nrows, int col) { return ui_rows(s, COLS - col) <= nrows; }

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

// the top right, beside the parrot: 12 letters at most when there's a signal to show
static const char *wifi_short(void) {
    if (!cvnet_adapter()) return "No adapter";
    if (no_radio()) return "Not a Pico 2 W";
    switch (wifi.state) {
    case CVNET_WIFI_ONLINE: return strlen(wifi.ssid) <= 12 ? wifi.ssid : "Online";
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
static bool status_seen;                // the list's cursor has moved since: an item's words there again
static bool want_reg = true;            // the site's lists to get, when online
static bool reg_ok;                     // the lists are in
static bool asked_wifi;                 // the Wi-Fi screen came up on its own once
static int recover_k, recovered;
static bool recovering;                 // (the second reading of the card, after the leftovers)
static int pending_key;                 // 1 or 4 pressed while the card was read: once it's read
static char note[33];

// The status: what happened, and after it what to press (act), in a band
// of two rows above the keys. What happened always fits (test/run.sh's
// words checks every one); where the act doesn't fit as well, it's left
// off, as the keys below have it.
static const char *status_act = "";

static void __attribute__((format(printf, 2, 3))) set_status(uint8_t fg, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status, sizeof status, fmt, ap);
    va_end(ap);
    status_ink = fg;
    status_act = "";
    status_seen = false;
}

static void set_act(const char *act) { status_act = act; }

// the status as it shows on nrows rows
static const char *status_text(int nrows) {
    static char s[sizeof status + 40];
    // (what to press goes with its status: none when the status was cleared)
    snprintf(s, sizeof s, "%s%s%s", status, status[0] && status_act[0] ? " " : "", status[0] ? status_act : "");
    if (!fits(s, nrows, 0)) snprintf(s, sizeof s, "%s", status);
    return s;
}

// The band: s on it, in the colour of how it went (the status's ink)
#define BAND_Y 155
static void band(uint8_t kind, const char *s) {
    if (!s[0]) return;
    const uint8_t bg = kind == C_LRED ? C_DRED : kind == C_LGREEN ? C_LGREEN : kind == C_LYELLOW ? UI_PICK : UI_CARD;
    const uint8_t fg = kind == C_LRED || kind == C_WHITE ? C_WHITE : C_BLACK;
    ui_fill(0, BAND_Y, VDP_W, 21, bg);
    ui_wrap(LEFT, ui_rows(s, COLS) == 1 ? BAND_Y + 7 : BAND_Y + 2, COLS, 2, 10, fg, s);
}
static bool band_status(void) {
    if (!status[0]) return false;
    band(status_ink, status_text(2));
    return true;
}

// the top of every page: the name, the Wi-Fi, and the menu's parrot and stripe
static void header(void) {
    const char *w = wifi_short();
    const bool on = cvnet_adapter() && !no_radio() && wifi.state == CVNET_WIFI_ONLINE;
    ui_bold(15, 8, C_WHITE, NAME);
    ui_right(on ? 212 : 232, 8, C_WHITE, w);
    if (on) ui_signal(216, 7, wifi.rssi, C_LGREEN);
    ui_fill(16, 18, 16, 2, UI_RED);
    ui_fill(32, 18, 16, 2, UI_PICK);
    ui_fill(48, 18, 16, 2, UI_CARD);
    ui_mark_face();
}

// a page that has the screen to itself: its name where the tabs would be
static void title(const char *s) {
    ui_fill(0, 24, VDP_W, 15, UI_CARD);
    ui_bold(15, 28, C_WHITE, s);
}

// how to do something, in three steps from row y
static void steps(int y, const char *one, const char *two, const char *three) {
    const char *const s[3] = {one, two, three};
    static const uint8_t colours[3] = {UI_RED, UI_PICK, UI_CARD};
    for (int i = 0; i < 3; i++) {
        ui_number(8, y + 14 * i, i + 1, colours[i]);
        ui_wrap(30, y + 14 * i + 2, 36, 1, 8, C_WHITE, s[i]);
    }
}

// a page's headline and the words under it, beside its picture
#define TEXT_X 80
static void headline(const char *head, uint8_t ink, const char *words) {
    ui_big(TEXT_X, 45, ink, head);
    ui_wrap(TEXT_X, 64, 28, 2, 9, C_WHITE, words);
}

// how to get an adapter
static void adapter_steps(void) {
    steps(109, "Plug a Pico 2 W into a USB hub.", "We set it up. It takes a minute.", "Pick your Wi-Fi network.");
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
    set_act(route && connect ? "Press 4 to fix it." : "Press 2 to try again.");
}
static void lists_failed(int r, const cvnet_job_t *j) { lists_failed_as(r, j, route_bug()); }

// ---- the tabs ----------------------------------------------------------------------------------
// The app's main screens are five pages, side by side: the stick's left and
// right go between them. (Wi-Fi setup, a Pico's setup and an install have the
// screen to themselves.)
enum { T_HOME, T_PLUGINS, T_CART, T_WIFI, T_HELP, TABS };
static int tab;
static int pick[TABS];                  // on Home, Cart and Wi-Fi: which of the page's choices; on Help: its page

// ---- the list on the screen -------------------------------------------------------------------
enum { R_ACTION, R_HEAD, R_ITEM };
typedef struct {
    uint8_t kind;
    uint8_t list;                       // R_HEAD
    int16_t item;                       // R_ITEM
} row_t;
static row_t lrows[ITEMS_MAX + 16];
static int nrows, cursor, top;
#define LIST_Y 61
#define LIST_H 12
#define LIST_ROWS 7                     // under the button, which is lrows[0] and stays put
static uint32_t moved_us;               // when the cursor last moved

static const char *const titles[] = {"", "Updates", "More plugins", "On the card twice", "Newer than ours",
                                     "From other places", "Can't be read", "Up to date"};

static bool fw_offered(void) { return fw_state == FW_OLD || fw_state == FW_OLDER_THAN_121; }

static bool tickable(const item_t *it) {
    if (it->state != ST_NONE) return false;     // done, or failed: 2 checks the card again
    if (it->list == L_UPDATE) return true;
    if (it->list == L_FRESH) return !it->clash;
    if (it->list == L_FIRMWARE) return fw_offered();
    return false;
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
    cursor = 0;
    top = 1;
}

static void cursor_at(int c) {
    cursor = c;
    moved_us = now_us;
    status_seen = true;
    if (c == 0) top = 1;                // (the headings above the first item)
    const int first = c > 1 && lrows[c - 1].kind == R_HEAD ? c - 1 : c;
    if (c && first < top) top = first;
    if (c >= top + LIST_ROWS) top = c - LIST_ROWS + 1;
}

static void move_cursor(int d) {
    int c = cursor;
    do {
        c += d;
        if (c < 0 || c >= nrows) return;
    } while (lrows[c].kind == R_HEAD);
    cursor_at(c);
}

// to the next group of the list, and round to the top
static void next_group(void) {
    int c = cursor + 1;
    while (c < nrows && lrows[c].kind != R_HEAD) c++;
    if (c + 1 < nrows) {
        cursor_at(c + 1);
        top = c + LIST_ROWS <= nrows ? c : nrows > LIST_ROWS ? nrows - LIST_ROWS : 1;
    } else {
        cursor_at(0);
    }
}

// to the first item of a list, or (failed) the first that didn't work
static void cursor_to(int list, bool failed) {
    for (int c = 0; c < nrows; c++) {
        if (lrows[c].kind != R_ITEM) continue;
        const item_t *it = &items[lrows[c].item];
        if (failed ? it->state != ST_FAILED : it->list != list) continue;
        cursor_at(c);
        return;
    }
    cursor_at(0);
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

// What's at the right of an item: its versions, or how it went. In at most
// room letters, so the name never has to give way: as much of it as fits.
// True if that's all of it.
static bool item_right(const item_t *it, char *out, int max, int room) {
    const card_plugin_t *cp = it->card >= 0 ? &card_plugins[it->card] : NULL;
    const reg_plugin_t *rp = it->reg >= 0 ? &reg_plugins[it->reg] : NULL;
    const char *st = state_words(it);
    const char *from = "", *to = "";
    if (st) {
        to = st;
    } else {
        switch (it->list) {
        case L_FIRMWARE:
            if (fw_state == FW_NEWEST) to = card_firmware;
            else from = card_firmware[0] ? card_firmware : "old", to = reg_fw.version;
            break;
        case L_UPDATE: from = cp->h.version; to = rp->version; break;
        case L_FRESH: to = it->clash ? "name taken" : rp->version; break;
        case L_TWICE: to = "2 copies"; break;
        case L_BAD: break;
        default: to = cp->h.version; break;
        }
    }
    const char *star = !st && it->list == L_CURRENT && !it->released ? "*" : "";
    if (snprintf(out, (size_t)max, "%s%s%s%s", from, from[0] ? UI_TO : "", to, star) <= room) return true;
    if (snprintf(out, (size_t)max, "%s%s", to, star) > room) out[0] = 0;
    return false;
}

#ifdef UPDATES_LOG
static void item_line(const item_t *it, char *out, int max) {   // (for the tests)
    char right[64];
    item_right(it, right, sizeof right, 63);
    const int nw = COLS - 5 - (int)strlen(right);
    snprintf(out, (size_t)max, "%s %-*s %s", tickable(it) ? (it->ticked ? "[x]" : "[ ]") : "   ", nw, item_name(it), right);
    for (; *out; out++) if (*out == 1) *out = '>';
}
#endif

// The words under the list for an item. Those with the site's words or
// the card's names in them may be longer than the two rows there: they take
// turns there then (show_plugins).
static const char *const W_FW_READY = "It's on your card. Press RESET and the menu installs it.";

static void detail_of(const item_t *it, char *out, int max) {
    const card_plugin_t *cp = it->card >= 0 ? &card_plugins[it->card] : NULL;
    const reg_plugin_t *rp = it->reg >= 0 ? &reg_plugins[it->reg] : NULL;
    char path[DIR_LEN + FILE_LEN];
    if (it->state == ST_FAILED || (it->state == ST_DONE && it->list == L_FIRMWARE)) {
        snprintf(out, (size_t)max, "%s", it->list == L_FIRMWARE && it->state == ST_DONE ?
                 W_FW_READY : it->why);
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
        snprintf(out, (size_t)max, "%s and %s. Delete one and press 2.", path, b);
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

// ---- installing ---------------------------------------------------------------------------------
enum { I_DOWNLOAD, I_PLACE };
static struct {
    int item;                           // items[], -1 between
    int phase;                          // I_*
    bool second;                        // on download.from (the GitHub release) now
    char dir[DIR_LEN], name[FILE_LEN], part[FILE_LEN + 8];
    uint32_t size;
    int done, failed, total;
    int percent;                        // the file's: the download is most of it, then its place on the card
    bool self;                          // the app updated itself
    bool firmware;                      // the cart's firmware alone, from its page
} ins;

static const char *const W_WRITE = "We couldn't write to the card. Check that it isn't locked.";
static const char *const W_MATCH = "The download didn't check out, so we didn't use it.";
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

// An install has ended: Home says how it went (the firmware alone: its page)
static bool after_install;
static void install_over(void) {
    after_install = true;
    tab = ins.firmware ? T_CART : T_HOME;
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
    install_over();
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
    install_over();
    if (ins.done && !ins.failed)
        set_status(C_LGREEN, ins.done == 1 ? "Done. 1 file is new on your SD card." : "Done. %d files are new on your SD card.", ins.done);
    else if (ins.done)
        set_status(C_LYELLOW, "%d done, %d didn't work.", ins.done, ins.failed);
    else
        set_status(C_LRED, "%s", "It didn't work. The list on Plugins says why.");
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
        ins.percent = 0;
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
            ins.percent = j.phase == CVNET_PHASE_CHECKING ? 70 : ins.size ? (int)(70ull * j.got / ins.size) : 0;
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
        ins.percent = 70 + 30 * card_job_percent() / 100;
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

// what's ticked (firmware: only the cart's firmware, ticked or not)
static void start_install(bool firmware) {
    ins.done = ins.failed = 0;
    ins.self = false;
    ins.firmware = firmware;
    int n = 0;
    for (int i = 0; i < nitems; i++)
        if (tickable(&items[i]) && (firmware ? items[i].list == L_FIRMWARE : items[i].ticked)) {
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
    ins.total = n;
    set_status(C_LYELLOW, "%s", "Leave the cart on until it's done.");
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
        char line[128], d[400];
        item_line(&items[i], line, sizeof line);
        detail_of(&items[i], d, sizeof d);
        printf("item %s|%s|%s\n", titles[items[i].list][0] ? titles[items[i].list] : "Firmware", line, d);
    }
#endif
    mode = M_LIST;
    after_install = false;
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
    after_install = false;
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
#define NET_ROWS 7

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
    title("Pick your Wi-Fi");
    if (!cvnet_adapter()) {
        ui_art(8, 44, ART_PICO, 0, 16);
        headline("No adapter", C_WHITE, "It's a small board that gets your cart online.");
        adapter_steps();
        band_status();
        ui_hints("2 Look again|0 Back");
        return;
    }
    ui_wrap(LEFT, 43, COLS, 2, 8, C_WHITE, wifi.state == CVNET_WIFI_NONE && !no_radio() ?
            "These are the networks near you." : wifi_long(2));
    if (scanning) ui_dots(96, 100, beat());
    for (int r = 0; r < NET_ROWS && net_top + r < nnets; r++) {
        const cvnet_net_t *n = &nets[net_top + r];
        const bool at = net_top + r == net_cursor;
        const int y = LIST_Y + LIST_H * r;
        if (at) ui_panel(8, y, 224, 12, UI_PICK);
        const uint8_t fg = at ? C_BLACK : C_WHITE;
        ui_text(12, y + 2, fg, n->ssid);
        if (n->secure) ui_lock(208, y + 2, fg);
        ui_signal(216, y + 2, n->rssi, fg);
    }
    ui_scroll(240, LIST_Y, NET_ROWS * LIST_H, net_top, NET_ROWS, nnets);
    if (!band_status())
        band(C_WHITE, nnets ? "Pick yours with the stick and press fire. A lock means it needs a password." :
                      scanning ? "" : "No networks found. Press 2 to look again.");
    ui_hints("FIRE Join|2 Again|3 Forget|0 Back");
}

static void show_joining(void) {
    title("Wi-Fi");
    ui_art(16, 60, ART_PICO, 0, 16);
    ui_big(96, 66, C_WHITE, "Joining");
    ui_text(96, 86, C_WHITE, "It can take a moment.");
    ui_dots(96, 104, beat());
    band_status();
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
    char field[80];
    title("Wi-Fi password");
    snprintf(field, sizeof field, "%s_", pw_len > 36 ? password + pw_len - 36 : password);
    ui_panel(8, 43, 240, 16, C_WHITE);
    ui_text(16, 47, C_BLACK, field);
    ui_panel(24, 62, 208, 62, UI_CARD);
    for (int y = 0; y < 4; y++) {
        const char *keys = (kb_shift ? kb_upper : kb_lower)[y];
        for (int k = 0; keys[k]; k++) {
            const char one[2] = {keys[k], 0};
            const bool at = y == kb_y && k == kb_x;
            if (at) ui_panel(32 + 16 * k, 64 + 15 * y, 16, 14, UI_PICK);
            ui_bold(32 + 16 * k + 4, 67 + 15 * y, at ? C_BLACK : C_WHITE, one);
        }
    }
    int x = 8;
    for (int k = 0; k < 5; k++) {
        const int w = 8 * (int)strlen(kb_buttons[k]) + 8;
        ui_button(x, 126, w, k == 0 && kb_shift ? "SHIFT" : kb_buttons[k], kb_y == 4 && k == kb_x);
        x += w;
    }
    ui_text(LEFT, 145, C_GRAY, "A USB keyboard on the hub works too.");
    band_status();
    ui_hints("FIRE Type|* Delete|# Join|0 Back");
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
#define QR_Y 43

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
            tab = T_HOME;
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

// the QR code, black on white with its quiet zone of 4, beside the words
static void draw_qr(void) {
    const int px = (qr.size + 8) * 3 <= 111 ? 3 : 2;
    const int x0 = 8, y0 = QR_Y;
    ui_fill(x0, y0, (qr.size + 8) * px, (qr.size + 8) * px, C_WHITE);
    for (int y = 0; y < qr.size; y++)
        for (int x = 0; x < qr.size;) {
            if (!qr_dark(&qr, x, y)) {
                x++;
                continue;
            }
            int run = 1;                // a row's dark run in one go
            while (x + run < qr.size && qr_dark(&qr, x + run, y)) run++;
            ui_fill(x0 + (4 + x) * px, y0 + (4 + y) * px, run * px, px, C_BLACK);
            x += run;
        }
}

static void beside_qr(int row, int nrows, uint8_t colour, const char *words) {
    ui_wrap(LEFT + CVFONT_W * QR_COL, QR_Y + 8 * row, COLS - QR_COL, nrows, 8, colour, words);
}

// (as the adapter has it: the tests try every phase)
static void show_setup_of(bool adapter, bool radio, bool on, const cvnet_setup_t *u) {
    char s[160];
    title("Set up your Wi-Fi");
    const bool waiting = su.starting || (on && !u->network[0]);
    if (!adapter || !radio || su.err || waiting || !on) {
        const char *w = !adapter ? "No Wi-Fi adapter. Plug it into the USB hub." :
                        !radio || su.err == CVNET_E_NO_RADIO ? W_NO_RADIO :
                        su.err ? cvnet_words(su.err, NULL) :
                        waiting ? "Starting the setup network..." : "Setup has stopped. Press 2 to start it again.";
        ui_art(16, 48, waiting ? ART_PHONE : ART_PICO, 0, 16);
        ui_wrap(88, 58, 26, 4, 11, !radio || su.err ? C_LRED : C_WHITE, w);
        if (waiting) ui_dots(88, 84, beat());
        else if (radio && su.err) ui_text(88, 106, C_WHITE, "Press 2 to try again.");
    } else {
        const char *step = NULL;        // what to do on the phone now
        uint8_t ink = C_WHITE;
        beside_qr(0, 1, UI_PICK, "With your phone:");
        if (u->phase == CVNET_SETUP_PHONE && su.qr_page && qr.size) {
            // a phone is on the network, the page isn't open on it yet
            beside_qr(2, 3, C_WHITE, "Scan the code again to open the setup page.");
            snprintf(s, sizeof s, "If the page doesn't open, tap %s in your phone's Wi-Fi settings.", u->network);
            beside_qr(6, 5, C_LYELLOW, s);
            snprintf(s, sizeof s, "Or open %s in its browser.", u->page);
            beside_qr(11, 3, C_WHITE, s);
        } else {
            beside_qr(2, 3, C_WHITE, "Scan the code with the camera, or join this network:");
            beside_qr(6, 1, C_LYELLOW, u->network);
            beside_qr(7, 1, C_WHITE, "Its password:");
            beside_qr(8, 1, C_LYELLOW, u->password);
            switch (u->phase) {
            case CVNET_SETUP_PHONE:
                snprintf(s, sizeof s, "A phone is on it. If no page opens, tap %s in its Wi-Fi settings.", u->network);
                break;
            case CVNET_SETUP_PAGE: snprintf(s, sizeof s, "Pick your network on the phone and type its password there."); break;
            case CVNET_SETUP_JOINING: snprintf(s, sizeof s, "Joining %s...", u->ssid); break;
            case CVNET_SETUP_ONLINE: snprintf(s, sizeof s, "Online through %s.", u->ssid); ink = C_LGREEN; break;
            case CVNET_SETUP_FAILED: snprintf(s, sizeof s, "%s", join_failed(u->ssid, u->why, 4, QR_COL)); ink = C_LRED; break;
            default: snprintf(s, sizeof s, "Then the setup page opens, or this code changes to open it."); break;
            }
            step = s;
        }
        if (step) beside_qr(10, 4, ink, step);
    }
    if (adapter && radio) band(C_WHITE, "No phone? Press 1 to pick your network here, with the stick or a USB keyboard.");
    ui_hints(adapter && radio && !waiting && !on ? "1 Use the TV|2 Try again|0 Back" :
             adapter && radio ? "1 Use the TV|0 Back" : "0 Back");
}

static void show_setup(void) {
    const bool on = cvnet_setup(&sus);
    show_setup_of(cvnet_adapter(), !no_radio(), on, &sus);
    if (on && sus.network[0] && qr.size && !su.err && !su.starting && !no_radio()) draw_qr();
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
#define PK_END_ROWS 8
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
    bool second;                        // the cursor is on the second of two buttons
} pk = {.self = -1};

static void pk_phase(int phase) {
    pk.phase = phase;
    pk.second = false;
    pk.t = time_us_32();
}

static uint32_t pk_ms(void) { return (time_us_32() - pk.t) / 1000; }

static void pk_end(uint8_t ink, const char *words, bool retry) {
    pk_phase(PK_END);
    if (snprintf(pk.end, sizeof pk.end, "%s", words) >= (int)sizeof pk.end) ui_cut(words);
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
                tab = T_HOME;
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
    const bool two = pk.phase == PK_ASK || pk.phase == PK_UPDATE_ASK || (pk.phase == PK_END && pk.retry);
    const bool pressed = e->kind == EV_FIRE || e->kind == EV_ENTER;
    const bool fire = pressed && !(two && pk.second);
    const bool no = (pressed && two && pk.second) || (e->kind == EV_KEY && e->key == 0) || e->kind == EV_ESC;
    if (two && (e->kind == EV_LEFT || e->kind == EV_UP)) pk.second = false;
    if (two && (e->kind == EV_RIGHT || e->kind == EV_DOWN)) pk.second = true;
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

static void two_buttons(const char *yes, const char *no) {
    const int w = 8 * (int)strlen(yes) + 16;
    ui_button(16, 134, w, yes, !pk.second);
    ui_button(24 + w, 134, 8 * (int)strlen(no) + 16, no, pk.second);
}

// a job on the Pico: what's going on, and how far it is (percent under 0: it can't be told)
static void pico_job(const char *what, int percent) {
    char s[16];
    ui_text(88, 50, C_WHITE, what);
    if (percent < 0) {
        ui_dots(88, 74, beat());
        return;
    }
    snprintf(s, sizeof s, "%d%%", percent);
    ui_big(88, 68, C_WHITE, s);
    ui_bar(16, 126, 224, 12, (uint32_t)percent, 100, UI_PICK, UI_CARD);
}

static void show_pico(void) {
    static const char *const W_LEAVE = "Leave it plugged in until it's done.";
    char s[160];
    title(pk.update ? "Update the Wi-Fi adapter" : "Set up a Wi-Fi adapter");
    ui_art(16, 48, ART_PICO, 0, 16);
    const int st = cvpico_state();
    const bool wrong = st == CVPICO_NOT_RP2350 || st == CVPICO_RP2040;
    switch (pk.phase) {
    case PK_ASK:
        ui_bold(88, 48, UI_PICK, "We found a Pico");
        ui_wrap(88, 62, 26, 2, 10, C_WHITE, "Set up this Pico as your Wi-Fi adapter?");
        ui_wrap(88, 88, 26, 4, 10, C_GRAY, "It takes less than a minute. For Wi-Fi it must be a Pico 2 W.");
        two_buttons("Yes, set it up", "Not now");
        ui_hints("<> Choose|FIRE OK|0 Not now");
        break;
    case PK_UPDATE_ASK:
        ui_bold(88, 48, UI_PICK, "Update it now?");
        snprintf(s, sizeof s, "Your adapter has %s.\nThe newest here is %s.", pk.was[0] ? pk.was : "an old version", PW_UF2_VERSION);
        ui_wrap(88, 62, 26, 3, 10, C_WHITE, s);
        ui_wrap(88, 96, 26, 2, 10, C_GRAY, "It keeps your Wi-Fi network.");
        two_buttons("Yes, update it", "Not now");
        band(C_LYELLOW, W_LEAVE);
        ui_hints("<> Choose|FIRE OK|0 Not now");
        break;
    case PK_CHECK:
        pico_job("Checking the firmware...", (int)(100u * (pk.at < PW_UF2_BLOCKS ? pk.at : PW_UF2_BLOCKS) / PW_UF2_BLOCKS));
        band(C_LYELLOW, W_LEAVE);
        break;
    case PK_BOOTSEL:
        pico_job("The adapter is restarting.", -1);
        band(C_LYELLOW, W_LEAVE);
        break;
    case PK_BUTTON:
        ui_bold(88, 48, UI_PICK, "Use its button");
        ui_wrap(88, 62, 26, 4, 10, C_WHITE, "This adapter needs a hand to get ready for its update.");
        steps(112, "Unplug the adapter from the hub.", "Hold the button on the Pico.", "Plug it back in, then let go.");
        if (wrong) band(C_LRED, drive_words(st));
        ui_hints("0 Stop");
        break;
    case PK_FIND:
        ui_bold(88, 48, UI_PICK, "Plug the Pico in");
        ui_wrap(88, 62, 26, 4, 10, C_WHITE, pk.lost ? "Nothing is broken. We start again as soon as it's back." :
                                                      "We start as soon as we see it.");
        steps(112, "Hold the button on the Pico.", "Plug it into the USB hub.", "Let go of the button.");
        if (wrong) band(C_LRED, drive_words(st));
        else if (pk.lost) band(C_LYELLOW, drive_words(CVPICO_LOST));
        ui_hints("0 Stop");
        break;
    case PK_WRITE:
        snprintf(s, sizeof s, "Writing Parrot Wi-Fi %s", PW_UF2_VERSION);
        pico_job(s, (int)(pk.send ? 100u * cvpico_written() / pk.send : 0));
        band(C_LYELLOW, W_LEAVE);
        break;
    case PK_RESTART:
        ui_bold(88, 48, C_LGREEN, "Done");
        ui_wrap(88, 62, 26, 2, 10, C_WHITE, "The Pico is restarting...");
        ui_dots(88, 88, beat());
        break;
    case PK_END:
        ui_wrap(88, 48, 26, PK_END_ROWS, 10, pk.end_ink, pk.end);
        if (pk.retry) two_buttons("Try again", "Back");
        else ui_button(16, 134, 64, "Back", true);
        ui_hints(pk.retry ? "<> Choose|FIRE OK|0 Back" : "FIRE Back");
        break;
    }
}

// ---- the USB page: key 9 from anywhere but the password (not in the help lines) -------------------
// What the cart's USB host has, for finding out why an adapter or a Pico
// isn't seen: each device with an address (red: not set up yet, so TinyUSB
// enumerates nothing else till it is), the drives set up and left alone,
// the adapter's serial port and HELLO, the Pico's state.
static bool usbpage;

static void __attribute__((format(printf, 3, 4))) say(int row, uint8_t fg, const char *fmt, ...) {
    char s[80];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    ui_text(LEFT, 8 * row, fg, s);
}

static const char *pico_state_name(int s) {
    static const char *const names[] = {"none", "checking", "ready", "not an RP2350", "RP2040",
                                        "writing", "done", "lost", "failed"};
    return s >= 0 && s < (int)(sizeof names / sizeof names[0]) ? names[s] : "?";
}

static void show_usb(void) {
    say(1, C_LYELLOW, "USB devices");
    say(2, C_GRAY, "Addr VID:PID    Hub Port  Set up");
    enum { DEVS = 11 };
    cvpico_usbdev_t d[DEVS];
    cvpico_usbinfo_t info;
    const int n = cvpico_usb_list(d, DEVS, &info);
    if (!n) say(3, C_LRED, " none (no hub, or nothing set up yet)");
    for (int i = 0; i < n; i++)
        say(3 + i, d[i].mounted ? C_WHITE : C_LRED, " %2u  %04X:%04X  %2u   %2u   %s", d[i].daddr, d[i].vid,
            d[i].pid, d[i].hub, d[i].port, d[i].mounted ? "yes" : "NO");
    say(14, C_WHITE, "Drives: %lu set up, %lu gone", (unsigned long)info.msc_mounts,
        (unsigned long)info.msc_umounts);
    if (info.msc_refused)
        say(15, C_WHITE, "Left alone: %lu, last %04X:%04X", (unsigned long)info.msc_refused, info.refused_vid,
            info.refused_pid);
    else
        say(15, C_WHITE, "Left alone: none");
    cvnet_link_t l;
    cvnet_link(&l);
    static const char *const states[] = {"none", "asking", "answered", "no answer"};
    say(16, C_WHITE, "Adapter: %s, HELLO %u%s", states[l.state & 3], l.hello_tries,
        l.hello_v1 ? ", protocol 1" : "");
    say(17, C_WHITE, "Its port: came %u, went %u, now %lu", l.mounts, l.umounts, (unsigned long)l.port);
    if (cvnet_adapter())
        say(18, C_WHITE, "Parrot Wi-Fi %s, protocol %d, 0x%04X", cvnet_adapter_version(), cvnet_adapter_protocol(),
            cvnet_adapter_features());
    say(19, C_WHITE, "Pico: %s   USB task: %lu us", pico_state_name(cvpico_state()),
        (unsigned long)cvusb_task_max_us());
}

// ---- the main pages ----------------------------------------------------------------------------------
// Each has a picture and a headline at the top, and under them what there is
// to choose, one after the other for the stick's up and down: a button, if
// there's something to do, then (on Home) a row for each thing that gets
// updated, with how it stands.
enum {
    A_NONE,
    A_UPDATE,                           // install what's ticked
    A_FIRMWARE,                         // install the cart's firmware
    A_WIFI, A_AGAIN, A_ADAPTER,         // keys 1, 2 and 4
    A_PLUGINS, A_CART, A_ADAPTER_PAGE,  // to a page
    A_FRESH, A_FAILED,                  // to the plugins: the new ones, or what didn't work
};
#define ACTS 8
static uint8_t acts[ACTS];              // the page's choices, in order
static int nacts;
static char act_label[ACTS][24];        // a button's words ("": a row of Home's)

static void act(int what, const char *label) {
    if (nacts == ACTS) return;
    snprintf(act_label[nacts], sizeof act_label[0], "%s", label);
    acts[nacts++] = (uint8_t)what;
}

// what the list has to offer
static struct {
    int updates, fresh, ticked, ticked_fresh;   // still to install
    bool firmware;                      // one of the updates is the cart's firmware
    bool firmware_done;                 // it's on the card, for the menu
    int failed;                         // plugins that didn't work
} offer;

static void count_offer(void) {
    memset(&offer, 0, sizeof offer);
    if (mode != M_LIST) return;
    for (int i = 0; i < nitems; i++) {
        const item_t *it = &items[i];
        if (it->list == L_FIRMWARE && it->state == ST_DONE) offer.firmware_done = true;
        if (it->list != L_FIRMWARE && it->state == ST_FAILED) offer.failed++;
        if (!tickable(it)) continue;
        if (it->list == L_FRESH) offer.fresh++;
        else offer.updates++;
        if (it->list == L_FIRMWARE) offer.firmware = true;
        offer.ticked += it->ticked;
        offer.ticked_fresh += it->ticked && it->list == L_FRESH;
    }
}

static bool working(void) { return mode == M_SCAN || mode == M_RECOVER || mode == M_GET_REG || mode == M_GET_FW; }
static bool waiting_online(void) {       // online, and the lists about to be got
    return mode == M_WAIT_NET && want_reg && cvnet_adapter() && wifi.state == CVNET_WIFI_ONLINE;
}
// the way to get an adapter, in place of Home's rows
static bool need_adapter(void) { return !cvnet_adapter() && mode == M_WAIT_NET; }

// the page's choices, as things stand
static void find_acts(void) {
    char s[24];
    nacts = 0;
    count_offer();
    if (tab == T_HOME) {
        if (mode == M_LIST) {
            if (after_install && ins.failed) act(A_FAILED, "See what happened");
            else if (offer.ticked && offer.ticked == offer.updates && !offer.ticked_fresh)
                act(A_UPDATE, offer.ticked == 1 ? "Update now" : "Update all");
            else if (offer.ticked) {
                snprintf(s, sizeof s, "Install %d ticked", offer.ticked);
                act(A_UPDATE, s);
            } else if (offer.updates) act(A_PLUGINS, "Choose updates");
            else if (offer.fresh) act(A_FRESH, "See new plugins");
            else act(A_AGAIN, "Check again");
        } else if (mode == M_NO_CARD) {
            act(A_AGAIN, "Try again");
        } else if (mode == M_WAIT_NET && cvnet_adapter() && !no_radio() && !waiting_online()) {
            if (wifi.state == CVNET_WIFI_NONE) act(A_WIFI, "Set up Wi-Fi");
            else if (wifi.state == CVNET_WIFI_ONLINE && route_bug()) act(A_ADAPTER, "Update adapter");
            else if (wifi.state == CVNET_WIFI_ONLINE) act(A_AGAIN, "Try again");
            else if (wifi.state == CVNET_WIFI_OFFLINE) act(A_WIFI, "Change Wi-Fi");
        }
        if (!need_adapter()) {
            act(A_PLUGINS, "");
            act(A_CART, "");
            act(A_ADAPTER_PAGE, "");
            act(A_ADAPTER_PAGE, "");
        }
    } else if (tab == T_CART) {
        if (offer.firmware) act(A_FIRMWARE, "Get it now");
        else if (mode == M_LIST && !offer.firmware_done) act(A_AGAIN, "Check again");
    } else if (tab == T_WIFI && cvnet_adapter() && !no_radio()) {
        act(A_WIFI, wifi.state == CVNET_WIFI_NONE ? "Set up Wi-Fi" : "Change Wi-Fi");
        if (adapter_old()) act(A_ADAPTER, "Update adapter");
    }
    if (tab != T_HELP && pick[tab] >= nacts) pick[tab] = nacts ? nacts - 1 : 0;
}

static void show_tabs(void) {
    static const char *const names[TABS] = {"Home", "Plugins", "Cart", "Wi-Fi", "Help"};
    ui_fill(0, 24, VDP_W, 15, UI_CARD);
    int x = 8;
    for (int i = 0; i < TABS; i++) {
        const int w = 8 * (int)strlen(names[i]) + 8;
        if (i == tab) {
            ui_panel(x, 25, w, 14, UI_PAGE);
            ui_fill(x, 35, w, 4, UI_PAGE);
        }
        ui_bold(x + 3, 28, i == tab ? UI_PICK : C_WHITE, names[i]);
        x += w;
    }
}

static void state_mark(int x, int y, int st, bool on) {
    static const uint8_t colours[] = {C_LGREEN, UI_PICK, C_WHITE, C_LRED};
    ui_state(x, y, st, on ? C_BLACK : colours[st]);
}

// The first of three that fits in room letters (the last always does)
static const char *first_fit(int room, const char *a, const char *b, const char *c) {
    return (int)strlen(a) <= room ? a : (int)strlen(b) <= room ? b : c;
}

// What a thing is and how it stands, on a row. signal: a network's bars too
// (0: none).
static void info_row(int y, bool on, int st, const char *what, const char *how, int signal) {
    const uint8_t fg = on ? C_BLACK : C_WHITE;
    state_mark(16, y, st, on);
    const int end = signal ? 220 : 240, from = end - CVFONT_W * (int)strlen(how);
    if (from >= 30 + CVFONT_W * (int)strlen(what) + 6) ui_text(30, y, fg, what);
    else if (from < 26) ui_cut(how);    // (a network's name can need the row)
    ui_right(end, y, fg, how);
    if (signal) ui_signal(224, y - 1, signal, fg);
}
#define ROW_ROOM(what) ((240 - 30 - 6) / CVFONT_W - (int)sizeof(what) + 1)

static int plugins_how(char *out, int max) {
    int updates = offer.updates - offer.firmware;
    if (mode == M_NO_CARD) snprintf(out, (size_t)max, "No SD card");
    else if (mode == M_SCAN || mode == M_RECOVER) snprintf(out, (size_t)max, "Looking...");
    else if (mode != M_LIST) snprintf(out, (size_t)max, "%d on your card", card_n);
    else {
        char u[24] = "Up to date";
        if (offer.failed) {
            snprintf(out, (size_t)max, "%d didn't work", offer.failed);
            return UI_BAD;
        }
        if (updates) snprintf(u, sizeof u, "%d update%s", updates, updates == 1 ? "" : "s");
        else if (!card_n) snprintf(u, sizeof u, "None yet");
        if (offer.fresh) snprintf(out, (size_t)max, "%s, %d new", u, offer.fresh);
        else snprintf(out, (size_t)max, "%s", u);
        return updates ? UI_NEW : card_n ? UI_OK : UI_WAIT;
    }
    return mode == M_NO_CARD ? UI_BAD : UI_WAIT;
}

static int firmware_how(char *out, int max) {
    char a[48], b[24];
    if (mode == M_NO_CARD || mode == M_SCAN) {
        snprintf(out, (size_t)max, "%s", mode == M_SCAN ? "Looking..." : "No SD card");
        return UI_WAIT;
    }
    const char *mine = card_firmware[0] ? card_firmware : "Before 1.21";
    if (mode != M_LIST || fw_state == FW_NONE || fw_state == FW_UNKNOWN) {
        snprintf(out, (size_t)max, "%s", mine);
        return UI_WAIT;
    }
    if (offer.firmware_done) {
        snprintf(out, (size_t)max, "Press RESET");
        return UI_NEW;
    }
    if (nitems && items[0].list == L_FIRMWARE && items[0].state == ST_FAILED) {
        snprintf(out, (size_t)max, "Didn't work");
        return UI_BAD;
    }
    snprintf(b, sizeof b, "%s", reg_fw.version);
    snprintf(a, sizeof a, fw_state == FW_NEWEST ? "%s, newest" : "%s" UI_TO "%s", mine, reg_fw.version);
    if (fw_state == FW_NEWEST) snprintf(b, sizeof b, "%s", mine);
    snprintf(out, (size_t)max, "%s", first_fit(ROW_ROOM("Cart firmware"), a, b, b));
    return fw_state == FW_NEWEST ? UI_OK : UI_NEW;
}

static int adapter_how(char *out, int max) {
    char a[48];
    const char *v = cvnet_adapter_version();
    if (!cvnet_adapter() || no_radio()) {
        snprintf(out, (size_t)max, "%s", no_radio() ? "Not a Pico 2 W" : "Not plugged in");
        return UI_BAD;
    }
    snprintf(a, sizeof a, adapter_old() ? "%s" UI_TO "%s" : "%s, newest", v[0] ? v : "?", PW_UF2_VERSION);
    snprintf(out, (size_t)max, "%s", first_fit(ROW_ROOM("Wi-Fi adapter"), a, v, v));
    return adapter_old() ? UI_NEW : UI_OK;
}

static int network_how(char *out, int max, int *signal) {
    *signal = 0;
    if (!cvnet_adapter() || no_radio()) {
        snprintf(out, (size_t)max, "Not connected");
        return UI_WAIT;
    }
    switch (wifi.state) {
    case CVNET_WIFI_ONLINE:
        *signal = wifi.rssi ? wifi.rssi : -1;
        snprintf(out, (size_t)max, "%s", wifi.ssid);
        return UI_OK;
    case CVNET_WIFI_JOINING: snprintf(out, (size_t)max, "Joining..."); return UI_WAIT;
    case CVNET_WIFI_OFFLINE: snprintf(out, (size_t)max, "Not connected"); return UI_BAD;
    default: snprintf(out, (size_t)max, "Not set up"); return UI_BAD;
    }
}

static void found_words(char *out, int max) {
    if (card_n == 0) snprintf(out, (size_t)max, "We didn't find any plugins on your SD card.");
    else if (card_n == 1) snprintf(out, (size_t)max, "We found 1 plugin on your SD card.");
    else snprintf(out, (size_t)max, "We found %d plugins on your SD card.", card_n);
}

// the page's first choices, its buttons, beside the picture
static void buttons_from(int y) {
    for (int i = 0; i < nacts; i++, y += 18) {
        if (!act_label[i][0]) return;
        ui_button(TEXT_X, y, 8 * (int)strlen(act_label[i]) + 16, act_label[i], i == pick[tab]);
    }
}

// the band on the main pages: the status, or what's in the way
static bool main_band(void) {
    if (mode == M_NO_CARD) band(C_LRED, card_why);
    else if (band_status()) return true;
    else if (mode == M_WAIT_NET && no_radio()) band(C_LRED, W_NO_RADIO);
    else if (mode == M_WAIT_NET && cvnet_adapter() && wifi.state == CVNET_WIFI_OFFLINE) band(C_LRED, wifi_long(2));
    else if (mode == M_WAIT_NET && cvnet_adapter() && wifi.state == CVNET_WIFI_JOINING) band(C_WHITE, wifi_long(2));
    else return false;
    return true;
}

static void show_home(void) {
    char s[80], head[24];
    ui_art(16, 43, ART_PARROT, 2, 16);
    bool dots = false;
    found_words(s, sizeof s);
    if (mode == M_LIST) {
        if (after_install && ins.failed) headline(ins.done ? "Nearly done" : "It didn't work", C_WHITE, "The Plugins page says why.");
        else if (after_install && ins.done && ins.item < 0 && !offer.ticked)
            headline("All done!", C_WHITE, offer.firmware_done ? "Press RESET. The menu installs the new firmware." :
                                                                 "Press RESET to go back to the menu.");
        else if (offer.updates) {
            snprintf(head, sizeof head, "%d update%s", offer.updates, offer.updates == 1 ? "" : "s");
            headline(head, C_WHITE, s);
        } else {
            headline(card_n ? "All up to date" : "No plugins yet", C_WHITE, s);
        }
    } else if (mode == M_NO_CARD) {
        headline("Card trouble", C_WHITE, "Check the SD card, then try again.");
    } else if (mode == M_SCAN || mode == M_RECOVER) {
        headline("One moment", C_WHITE, "Reading the SD card...");
        dots = true;
    } else if (working() || waiting_online()) {
        headline("One moment", C_WHITE, "Looking for updates...");
        dots = true;
    } else if (!cvnet_adapter()) {
        headline("Get online", C_WHITE, "You need a Wi-Fi adapter. Here's how to add one:");
    } else if (no_radio()) {
        headline("Wrong Pico", C_WHITE, "It looks the same, but it must be a Pico 2 W.");
    } else if (wifi.state == CVNET_WIFI_NONE) {
        headline("Nearly there", C_WHITE, "Connect to your Wi-Fi to look for updates.");
    } else if (wifi.state == CVNET_WIFI_JOINING) {
        headline("Connecting", C_WHITE, "It can take a moment.");
        dots = true;
    } else if (wifi.state == CVNET_WIFI_OFFLINE) {
        headline("Not online", C_WHITE, "We go on by ourselves once the Wi-Fi is back.");
    } else {
        headline("No luck", C_WHITE, "We couldn't look for updates.");
    }
    if (dots) ui_dots(TEXT_X, 88, beat());
    buttons_from(84);
    if (need_adapter()) {
        adapter_steps();
        main_band();
    } else {
        static const char *const what[4] = {"Plugins", "Cart firmware", "Wi-Fi adapter", "Wi-Fi"};
        const bool close = main_band();         // (the rows move up for it)
        const int y0 = close ? 101 : 107, pitch = close ? 13 : 17, h = close ? 12 : 14;
        for (int i = 0; i < 4; i++) {
            char how[48];
            int signal = 0;
            const int st = i == 0 ? plugins_how(how, sizeof how) : i == 1 ? firmware_how(how, sizeof how) :
                           i == 2 ? adapter_how(how, sizeof how) : network_how(how, sizeof how, &signal);
            const bool on = pick[T_HOME] == nacts - 4 + i;
            ui_panel(8, y0 + pitch * i, 240, h, on ? UI_PICK : UI_CARD);
            info_row(y0 + pitch * i + h / 2 - 4, on, st, what[i], how, signal);
        }
    }
    ui_hints(nacts ? "<> Pages|FIRE Choose|2 Check again" : "<> Pages|2 Check again");
}

static void show_plugins(void) {
    static char d[400];
    char s[80];
    if (mode != M_LIST) {
        ui_art(16, 60, ART_CARD, 0, 16);
        ui_big(96, 62, C_WHITE, "Plugins");
        if (mode == M_NO_CARD) snprintf(s, sizeof s, "They're on your SD card.");
        else if (mode == M_SCAN || mode == M_RECOVER) snprintf(s, sizeof s, "Reading the SD card...");
        else found_words(s, sizeof s);
        const int n = ui_wrap(96, 82, 25, 2, 10, C_WHITE, s);
        if (working() || waiting_online()) ui_dots(96, 114, beat());
        else if (mode == M_WAIT_NET) ui_wrap(96, 88 + 10 * n, 25, 3, 10, C_GRAY, cvnet_adapter() && wifi.state == CVNET_WIFI_ONLINE ?
                                          "Press 2 to look for updates again." : "Get online to see which ones have updates.");
        main_band();
        ui_hints("<> Pages|1 Wi-Fi|2 Check again");
        return;
    }
    if (offer.ticked) snprintf(s, sizeof s, "Install %d ticked", offer.ticked);
    else snprintf(s, sizeof s, "Nothing ticked");
    ui_button(8, 42, 224, s, cursor == 0);
    for (int r = 0; r < LIST_ROWS && top + r < nrows; r++) {
        const row_t *lr = &lrows[top + r];
        const int y = LIST_Y + LIST_H * r;
        if (lr->kind == R_HEAD) {
            ui_bold(8, y + 2, C_LBLUE, titles[lr->list]);
            continue;
        }
        const item_t *it = &items[lr->item];
        const bool at = top + r == cursor;
        if (at) ui_panel(8, y, 224, 12, UI_PICK);
        const uint8_t fg = at ? C_BLACK : it->state == ST_FAILED ? C_LRED : it->state == ST_DONE ? C_LGREEN :
                           it->list >= L_TWICE ? C_GRAY : C_WHITE;
        if (tickable(it)) ui_tick(16, y + 2, it->ticked, at ? C_BLACK : it->ticked ? C_LGREEN : C_WHITE);
        else if (it->state == ST_DONE || it->list == L_CURRENT) state_mark(16, y + 2, UI_OK, at);
        else if (it->state == ST_FAILED) state_mark(16, y + 2, UI_BAD, at);
        const char *name = item_name(it);
        item_right(it, s, sizeof s, 33 - (int)strlen(name) - 1);
        ui_text(28, y + 2, fg, name);
        ui_right(230, y + 2, fg, s);
    }
    ui_scroll(240, LIST_Y, LIST_ROWS * LIST_H, top - 1, LIST_ROWS, nrows - 1);
    // the band: how things went, until the cursor moves; then the item's words
    const item_t *here = lrows[cursor].kind == R_ITEM ? &items[lrows[cursor].item] : NULL;
    if (status[0] && !status_seen) {
        band_status();
    } else {
        d[0] = 0;
        if (here) {
            const item_t *it = here;
            int n = 0;
            if (it->list == L_UPDATE && it->state == ST_NONE &&     // (its versions, if the row had no room)
                !item_right(it, s, sizeof s, 33 - (int)strlen(item_name(it)) - 1))
                n = snprintf(d, sizeof d, "%s to %s. ", card_plugins[it->card].h.version, reg_plugins[it->reg].version);
            detail_of(it, d + n, (int)sizeof d - n);
        } else {
            snprintf(d, sizeof d, "%s", offer.ticked ? "Fire downloads and installs the ticked ones." :
                                        offer.updates || offer.fresh ? "Move down the list and tick what you want with fire." :
                                        "There's nothing to install. Move down to see what's on your card.");
        }
        // two rows at a time, a few seconds each
        const int pages = (ui_rows(d, COLS) + 1) / 2;
        const char *at = d;
        for (int k = pages > 1 ? (int)((now_us - moved_us) / 4000000u) % pages * 2 : 0; k > 0; k--) {
            int len;
            at = ui_row(at, COLS, &len);
        }
        for (int k = 0; k < 2 && *at; k++) {
            int len;
            char row[COLS + 1];
            const char *next = ui_row(at, COLS, &len);
            snprintf(row, sizeof row, "%.*s", len, at);
            ui_text(LEFT, BAND_Y - 3 + 10 * k, C_GRAY, row);
            at = next;
        }
    }
    snprintf(s, sizeof s, "%s%s* Next group", !here ? "<> Pages|" : tickable(here) ? "FIRE Tick|" : "",
             !offer.ticked ? "" : here ? "# Install|" : "FIRE Install|");
    ui_hints(s);
}

static void show_cart(void) {
    char s[120];
    ui_art(8, 41, ART_CART, 0, 16);
    const item_t *fw = mode == M_LIST && nitems && items[0].list == L_FIRMWARE ? &items[0] : NULL;
    if (offer.firmware_done) {
        headline("Ready", C_LGREEN, "The new firmware is on your SD card. Press RESET.");
    } else if (fw && fw->state == ST_FAILED) {
        headline("It didn't work", C_WHITE, "Your cart is fine. Nothing changed.");
    } else if (offer.firmware) {
        headline("New firmware", C_WHITE, fw_state == FW_OLD ? "" : "Yours is older than 1.21.");
        snprintf(s, sizeof s, "Your cart: %s", card_firmware);
        if (fw_state == FW_OLD) ui_text(TEXT_X, 64, C_WHITE, s);
        snprintf(s, sizeof s, "Newest: %s", reg_fw.version);
        ui_text(TEXT_X, 73, C_WHITE, s);
    } else {
        const char *mine = card_firmware[0] ? card_firmware : "older than 1.21";
        const bool newest = fw && fw_state == FW_NEWEST;
        snprintf(s, sizeof s, newest ? "Firmware %s, the newest." : "Your cart has firmware %s.", mine);
        headline(newest ? "Up to date" : "Firmware", C_WHITE, mode == M_NO_CARD ? "Put the SD card in first." :
                 mode == M_SCAN ? "Reading the SD card..." : s);
    }
    buttons_from(86);
    if (fw && fw->state == ST_FAILED) {
        band(C_LRED, fw->why);
    } else if (!main_band() && mode == M_WAIT_NET) {
        band(C_WHITE, "Get online and we'll look for a newer one.");
    }
    if (offer.firmware || offer.firmware_done)
        steps(112, "We put it on your SD card.", "Press RESET for the cart's menu.", "The menu installs it.");
    else
        ui_wrap(LEFT, 114, COLS, 3, 11, C_GRAY, "Firmware is the program that runs your cart. When there's a new one, "
                                               "you can get it here.");
    ui_hints(nacts ? "<> Pages|FIRE Choose|2 Check again" : "<> Pages|2 Check again");
}

static void show_wifi_page(void) {
    char how[48];
    int signal;
    ui_art(8, 44, ART_PICO, 0, 16);
    if (!cvnet_adapter()) {
        headline("No adapter", C_WHITE, "It's a small board that gets your cart online.");
        adapter_steps();
    } else {
        if (no_radio()) headline("Wrong Pico", C_WHITE, "It must be a Pico 2 W.");
        else switch (wifi.state) {
        case CVNET_WIFI_ONLINE: headline("Online", C_LGREEN, ""); break;
        case CVNET_WIFI_JOINING: headline("Connecting", C_WHITE, ""); break;
        case CVNET_WIFI_OFFLINE: headline("Not online", C_WHITE, ""); break;
        default: headline("No Wi-Fi yet", C_WHITE, ""); break;
        }
        if (!no_radio()) buttons_from(65);
        int st = network_how(how, sizeof how, &signal);
        info_row(119, false, st, "Network", how, signal);
        st = adapter_how(how, sizeof how);
        info_row(133, false, st, "Wi-Fi adapter", how, 0);
    }
    if (!main_band() && cvnet_adapter() && !no_radio())
        ui_text(30, 153, C_GRAY, "The adapter remembers your network.");
    ui_hints(nacts ? "<> Pages|FIRE Choose|2 Check again" : "<> Pages|2 Check again");
}

// ---- Help: what the app does, a page at a time
static const struct {
    const char *head;
    const char *const *art;
    const char *words, *more;
} help[] = {
    {"Hello!", ART_PARROT, "Online Updater keeps your cart up to date over Wi-Fi.",
     "It looks at your SD card, finds what's new, and puts it on the card for you. You don't need a computer."},
    {"Plugins", ART_CARD, "Plugins are the games and apps on your SD card.",
     "The ones with updates are ticked already. Tick any new ones you'd like too, then choose Install."},
    {"Your cart", ART_CART, "Firmware is the program that runs your cart.",
     "We put the new one on the SD card. Press RESET, and the cart's menu installs it."},
    {"The adapter", ART_PICO, "It's a Raspberry Pi Pico 2 W, in a USB hub with power.",
     "Plug a new one in and we set it up. It keeps your Wi-Fi password. The SD card never has it."},
    {"Safe to use", ART_PHONE, "We check every download before it replaces anything.",
     "If the power goes off, you still have the old one. We finish the job next time."},
};
#define HELPS ((int)(sizeof help / sizeof help[0]) + 1)

static void show_help(void) {
    const int p = pick[T_HELP];
    char s[40];
    if (p < HELPS - 1) {
        ui_art(16, 46, help[p].art, 0, 16);
        ui_big(96, 46, UI_PICK, help[p].head);
        ui_wrap(96, 68, 25, 4, 10, C_WHITE, help[p].words);
        ui_wrap(16, 118, 37, 3, 11, C_WHITE, help[p].more);
    } else {
        static const char *const keys[][2] = {{"<>", "Change the page"}, {"^v", "Move"}, {"FIRE", "Choose, or tick"},
                                              {"#", "Install what's ticked"}, {"1", "Set up Wi-Fi"}, {"2", "Check again"}};
        ui_big(16, 44, UI_PICK, "The buttons");
        for (int i = 0; i < 6; i++) {
            ui_key(16, 63 + 12 * i, keys[i][0]);
            ui_text(56, 65 + 12 * i, C_WHITE, keys[i][1]);
        }
        ui_wrap(16, 138, 37, 2, 9, C_GRAY, "RESET, or both fire buttons and * held for 2 seconds: back to the menu.");
    }
    for (int i = 0; i < HELPS; i++) ui_panel(16 + 8 * i, 162, 6, 6, i == p ? UI_PICK : UI_CARD);
    snprintf(s, sizeof s, "Version %s", VERSION);
    ui_right(240, 161, C_GRAY, s);
    ui_hints("<> Pages|^v More help|FIRE Next");
}

// ---- installing: the screen to itself
static void show_install(void) {
    char s[48];
    title("Updating your SD card");
    ui_art(16, 43, ART_CARD, 0, 16);
    const int at = ins.done + ins.failed;
    if (ins.item >= 0) {
        const item_t *it = &items[ins.item];
        snprintf(s, sizeof s, "%d of %d", at + 1, ins.total);
        ui_big(88, 46, C_WHITE, s);
        const char *name = item_name(it);
        if (strlen(name) <= 19) ui_bold(87, 68, UI_PICK, name);
        else ui_wrap(88, 66, 26, 2, 9, UI_PICK, name);
        const char *st = state_words(it);
        ui_text(88, 88, C_WHITE, st ? st : "");
        ui_text(16, 106, C_WHITE, "This one");
        ui_bar(16, 116, 224, 8, (uint32_t)ins.percent, 100, UI_PICK, UI_CARD);
        ui_text(16, 130, C_WHITE, "All of them");
        ui_bar(16, 140, 224, 8, (uint32_t)(100 * at + ins.percent), (uint32_t)(100 * ins.total), C_LGREEN, UI_CARD);
    }
    band_status();
}

// ---- the screen, as the mode has it -----------------------------------------------------------------
static bool on_tabs(void) {
    return mode == M_NO_CARD || mode == M_LIST || mode == M_WAIT_NET || working();
}

static void show(void) {
    if (usbpage) {
        ui_mark_face();
        show_usb();
        if (status[0]) ui_wrap(LEFT, 160, COLS, 2, 8, status_ink, status_text(2));
        ui_hints("9 Back");
        return;
    }
    header();
    if (on_tabs()) {
        show_tabs();
        switch (tab) {
        case T_HOME: show_home(); break;
        case T_PLUGINS: show_plugins(); break;
        case T_CART: show_cart(); break;
        case T_WIFI: show_wifi_page(); break;
        default: show_help(); break;
        }
        return;
    }
    switch (mode) {
    case M_INSTALL: show_install(); break;
    case M_WIFI: show_wifi(); break;
    case M_JOINING: show_joining(); break;
    case M_PASSWORD: show_password(); break;
    case M_SETUP: show_setup(); break;
    case M_PICO: show_pico(); break;
    }
}

// ---- events ----------------------------------------------------------------------------------------
static bool is_fire(const ev_t *e) { return e->kind == EV_FIRE || e->kind == EV_ENTER || (e->kind == EV_CHAR && e->key == ' '); }

static void list_event(const ev_t *e) {
    if (e->kind == EV_UP) move_cursor(-1);
    if (e->kind == EV_DOWN) move_cursor(1);
    if (e->kind == EV_KEY && e->key == CVIN_STAR) next_group();
    if (is_fire(e)) {
        if (lrows[cursor].kind == R_ACTION) {
            start_install(false);
        } else if (lrows[cursor].kind == R_ITEM) {
            item_t *it = &items[lrows[cursor].item];
            if (tickable(it)) it->ticked = !it->ticked;
        }
    }
}

static void to_tab(int t) {
    tab = t;
    if (t == T_HELP) pick[T_HELP] = 0;
}

static void event(ev_t e);
static uint32_t button_us;              // when Home's button last changed

static void choose(void) {
    find_acts();
    if (pick[tab] >= nacts) return;
    const int what = acts[pick[tab]];
    // a button that came up under the thumb just now isn't what fire was for
    if (tab == T_HOME && act_label[pick[tab]][0] && now_us - button_us < 300000u) return;
    switch (what) {
    case A_UPDATE: start_install(false); break;
    case A_FIRMWARE: start_install(true); break;
    case A_WIFI: event((ev_t){EV_KEY, 1}); break;
    case A_AGAIN: event((ev_t){EV_KEY, 2}); break;
    case A_ADAPTER: event((ev_t){EV_KEY, 4}); break;
    case A_CART: to_tab(T_CART); break;
    case A_ADAPTER_PAGE: to_tab(T_WIFI); break;
    case A_PLUGINS:
    case A_FRESH:
    case A_FAILED:
        to_tab(T_PLUGINS);
        if (mode != M_LIST || what == A_PLUGINS) break;
        cursor_to(L_FRESH, what == A_FAILED);
        break;
    }
}

// what's the tabs' own: true if e was
static bool tab_event(const ev_t *e) {
    if (e->kind == EV_LEFT || e->kind == EV_RIGHT) {
        to_tab((tab + (e->kind == EV_LEFT ? TABS - 1 : 1)) % TABS);
        return true;
    }
    if ((e->kind == EV_KEY && e->key == 0) || e->kind == EV_ESC) {
        to_tab(T_HOME);
        return true;
    }
    if (mode == M_LIST && e->kind == EV_KEY && e->key == CVIN_HASH) {
        start_install(false);
        return true;
    }
    if (tab == T_PLUGINS) {
        if (mode == M_LIST) list_event(e);
        return e->kind != EV_KEY;
    }
    const int n = tab == T_HELP ? HELPS : nacts;
    if (e->kind == EV_UP && pick[tab] > 0) pick[tab]--;
    if (e->kind == EV_DOWN && pick[tab] + 1 < n) pick[tab]++;
    if (is_fire(e)) {
        if (tab == T_HELP) pick[tab] = (pick[tab] + 1) % n;
        else choose();
    }
    return e->kind != EV_KEY;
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
    if (mode == M_JOINING || mode == M_INSTALL) return;
    if (tab_event(&e)) return;
    // 1, 2 and 4 work while the site's lists download: they stop the
    // download and go at once. While the card is read (and a cut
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
    if (e.kind == EV_KEY && e.key == 1) {
        if (has_setup()) open_setup(mode);
        else open_wifi();
        return;
    }
    if (e.kind == EV_KEY && e.key == 4 && adapter_old()) {
        open_pico(PK_UPDATE_ASK, true);
        return;
    }
    if (e.kind == EV_KEY && e.key == 2) start_check();
}

// Home's button starts under the cursor when things change
static void watch_home(void) {
    static uint8_t was;
    const int t = tab;
    tab = T_HOME;
    find_acts();
    const uint8_t now = nacts && act_label[0][0] ? acts[0] : A_NONE;
    if (now != was) {
        was = now;
        button_us = now_us;
        pick[T_HOME] = 0;
    }
    tab = t;
    find_acts();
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
            tab = T_HOME;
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

// ---- the screen ------------------------------------------------------------------------------------
static cvs_t screen;
static uint8_t list[CVS_LIST_MAX];

// The page, if anything on it is new (ui.h). While a bar moves, ten
// pictures a second are plenty: the pass has the card and the USB to see to.
static void draw(canvas_t *c, bool all, void *ctx) {
    (void)ctx;
    static uint32_t drawn, drawn_us;
    ui_begin(NULL);
    show();
    const uint32_t sum = ui_end();
    if (!all) {
        if (sum == drawn) return;
        if ((mode == M_INSTALL || mode == M_PICO) && now_us - drawn_us < 100000u) return;
    }
    drawn = sum;
    drawn_us = now_us;
    ui_tiles_before(c);
    ui_begin(c);
    ui_fill(0, 0, VDP_W, VDP_H, UI_PAGE);
    show();
    ui_end();
    ui_tiles_after(c, all);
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

// the status: what happened in the band's two rows, and what to press after
// it, whole, where that fits too (Home's button says it as well)
static void need_status(const char *what) {
    need(fits(status, 2, 0), what, status);
    const char *s = status_text(2);
    need(fits(s, 2, 0) && !strncmp(s, status, strlen(status)), what, s);
    need(!strcmp(s, status) || !strcmp(s + strlen(s) - strlen(status_act), status_act), what, s);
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

static void show_page(void) {
    ui_begin(NULL);
    show();
    ui_end();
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
        need(ui_rows(pk.end, 26) <= PK_END_ROWS, "the Pico's end", pk.end);
    }
    pk_still("0.123456789.1234");
    need(ui_rows(pk.end, 26) <= PK_END_ROWS, "the Pico's end", pk.end);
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
    // the pages: the longest names and versions, in every state there is
    static const char *const names[] = {"WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", "The Long And Winding Road Racer!", "NES"};
    static const char *const versions[] = {"0.123456789.1234", "10.12.100", "0.1.0"};
    card_n = reg_n = 1;
    for (int n = 0; n < 9; n++) {
        snprintf(card_plugins[0].h.name, sizeof card_plugins[0].h.name, "%s", names[n / 3]);
        snprintf(card_plugins[0].h.version, sizeof card_plugins[0].h.version, "%s", versions[n % 3]);
        snprintf(card_plugins[0].file, sizeof card_plugins[0].file, "%s.CVP", names[n / 3]);
        snprintf(reg_plugins[0].name, sizeof reg_plugins[0].name, "%s", names[n / 3]);
        snprintf(reg_plugins[0].version, sizeof reg_plugins[0].version, "%s", versions[n % 3]);
        snprintf(card_firmware, sizeof card_firmware, "%s", versions[n % 3]);
        snprintf(reg_fw.version, sizeof reg_fw.version, "%s", versions[n % 3]);
        nitems = 2;
        for (int l = L_UPDATE; l <= L_CURRENT; l++)
            for (int st = ST_NONE; st <= ST_FAILED; st++)
                for (int f = FW_NONE; f <= FW_UNKNOWN; f++) {
                    items[0] = (item_t){.list = L_FIRMWARE, .card = -1, .reg = -1, .ticked = true, .state = (uint8_t)st, .why = W_WRITE};
                    items[1] = (item_t){.list = (uint8_t)l, .ticked = true, .state = (uint8_t)st, .why = W_CLUSTERS};
                    snprintf(items[1].said, sizeof items[1].said, st == ST_DONE ? "Updated to %s" : "Downloading 100%%", versions[n % 3]);
                    items[0].ticked = f & 1;
                    fw_state = f;
                    mode = M_LIST;
                    build_rows();
                    for (int a = 0; a < 2; a++)
                        for (cursor = 0; cursor < nrows; cursor++)
                            for (tab = 0; tab < TABS; tab++) {
                                after_install = a;
                                ins.done = ins.failed = 1;
                                find_acts();
                                show_page();
                            }
                    memset(&ins, 0, sizeof ins);
                    ins.item = 1;
                    ins.done = 99;
                    ins.total = 100;
                    mode = M_INSTALL;
                    if (st >= ST_WAITING && st <= ST_WRITING) show_page();
                    mode = M_WAIT_NET;
                    for (tab = 0; tab < TABS; tab++) {
                        find_acts();
                        show_page();
                    }
                }
    }
    tab = T_HELP;
    for (pick[T_HELP] = 0; pick[T_HELP] < HELPS; pick[T_HELP]++) show_page();
    mode = M_NO_CARD;
    for (tab = 0; tab < TABS; tab++) {
        find_acts();
        show_page();
    }
    mode = M_PICO;
    for (int ph = PK_ASK; ph <= PK_END; ph++)
        for (int k = 0; k < 4; k++) {
            pk.phase = ph;
            pk.update = k & 1;
            pk.lost = pk.retry = k & 2;
            snprintf(pk.was, sizeof pk.was, "%s", versions[0]);
            show_page();
        }
    ssid_k = 0;
    while (next_ssid(ssid)) {
        ui_begin(NULL);
        info_row(100, false, UI_OK, "Wi-Fi", ssid, -50);
        info_row(100, false, UI_OK, "Network", ssid, -50);
        ui_end();
    }
    printf("words: %d texts tried, %d too long; %u cut on the screen\n", words_n, words_bad, ui_cuts);
    return words_bad || ui_cuts ? 1 : 0;
}
#endif

int main(void) {
    static const cvk_config_t cfg = {rom_image, addr_line, data_bit, handoff_bin, HANDOFF_BIN_LEN};
    cvk_start(&cfg);
    cvs_init(&screen);
    cvin_init(&in);
    cvk_note(NAME);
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
        t_step = now_us = t;
        input_step(t);
        watch_home();
        for (int i = 0; i < evq_n; i++) event(evq[i]);
        evq_n = 0;
        if (!busy) step();
        watch_home();
#ifdef UPDATES_LOG
        ui_begin(NULL);                 // (each step's page in the tests' log, whatever the console is up to)
        show();
        ui_end();
#endif
        size_t n = cvs_update(&screen, draw, NULL, list, sizeof list - UI_SPRITE_ROOM, t);
        if (n && screen.out_full) n = ui_sprites(&screen.vdp, list, n);     // the parrot at the top right
        if (n) cvk_list(list, n, screen.out_full, screen.seq);
    }
}
