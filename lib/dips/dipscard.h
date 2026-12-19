// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Parrot Cart contributors
//
// dipscard.h -- a game's switches kept on the card, and the page in the
// plugin's loop.
//
// The file is <set>.dip in the set's folder (where the menu found the
// plugin's first NEEDS file, as <set>.nv is kept), DIPS_FILE bytes. <set>
// is that file's default name without its extension (CVPLUGIN_NEED0's:
// /ARCADE/digdug.zip, digdug.dip), the name the menu makes it by. It's made
// the first time the page changes something, so a card whose user never
// opens the page gets no file.
//
// Making a file takes fsro's fs_create() and the writing it brings, code
// and buffers (.bss): 14 to 20 KB of the plugin's RAM in the plugins
// measured, which a plugin that keeps no save of its own doesn't otherwise
// have (build once without DIPS_NO_CREATE and compare the "bytes free"
// lines to know). A plugin short of RAM builds with DIPS_NO_CREATE: from firmware 1.14 the menu
// makes the file (16 zero bytes) before the plugin starts, for a plugin
// with `USES dips` in its cvcart_plugin(), and dips_save() writes into it.
// Under an older menu the page still works until the cart is switched off,
// and says the settings aren't saved. Every dips plugin has `USES dips`.
//
// The file is found with fs_find() (lib/arcade links it already) and read
// and written a sector at a time by its first cluster, without fs_open(),
// so the file the plugin keeps open for its NVRAM stays open. Writing takes
// a few milliseconds (more the first time, when it's made), while the page
// is up, where a list the console runs twice is the page again.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cvsd.h"
#include "dips.h"

// The set's folder, into out (FS_LNAME bytes): the folder of the first
// NEEDS file as the menu found it (cvsd_need(0)); under an older menu, the
// default path's folder if the file's there, else home if that's a folder
// (NULL: none), else the top folder. Returns out, or "/".
const char *dips_folder(fs_t *fs, const char *home, char *out);

// <set>.dip in folder: true if a good one was there, and then d->port (and
// d->edit) are its settings and d->loaded is true. d->kept says whether a
// change can be kept. sector: 512 bytes of scratch.
bool dips_load(dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]);
// d->port to <set>.dip in folder, made the first time (with
// DIPS_NO_CREATE: only if it's there): true if written (fs_set_writer() first)
bool dips_save(const dips_t *d, fs_t *fs, const char *folder, uint8_t sector[512]);

// ---- the page in the plugin's loop -------------------------------------------------------
// What the plugin does for the page, each with its ctx:
typedef struct {
    // the page opens: the game stops where it is; the screen black, sprites
    // off (dips_arc_open() for a lib/arcade screen)
    void (*open)(void *ctx);
    // one list of the page, in place of the game's: dips_draw() when
    // dips.dirty, then a plain list with the sound off (dips_arc_list())
    void (*page)(void *ctx);
    // the page has closed. changed: the board's ports from dips_port(), and
    // the board started again with its NVRAM kept (or, DIPS_LIVE, carrying
    // on); the file is saved already. Not changed: the game's whole picture
    // drawn again. Either way the late count starts again.
    void (*back)(void *ctx, bool changed);
} dips_calls_t;

// Once a list, with the keys (dips_keys()): true when it's the game's turn
// (its list as before), false when the page had this list. A change is
// saved to folder before back() (d->saved says if it was; fs NULL: the
// plugin saves it itself in back(), as one whose fs_t lives in a scratch
// buffer must, after mounting the card again).
bool dips_frame(dips_t *d, unsigned keys, fs_t *fs, const char *folder, uint8_t sector[512], const dips_calls_t *c,
                void *ctx);
