// test/reg/reg_test.c -- where src/reg.c puts a new plugin, and that an
// update stays where the old plugin is. registry.json with its own
// card_folders, without it (the built-in table), with an empty one and with
// bad folders in it. Built and run by test/reg/run.sh.
// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>

#include "card.h"
#include "reg.h"

// ---- what reg.c needs of card.c ------------------------------------------------------
char card_dirs[DIRS_MAX][DIR_LEN];
int card_ndirs;
card_plugin_t card_plugins[CARD_MAX];
int card_n;
bool card_more;
char card_firmware[17];

void card_path(const card_plugin_t *p, char *out, int max) {
    snprintf(out, (size_t)max, "%s/%s", card_dirs[p->dir] + 1, p->file);
}

int vercmp(const char *a, const char *b) {
    for (int k = 0; k < 3; k++) {
        long x = 0, y = 0;
        while (*a >= '0' && *a <= '9') x = x * 10 + (*a++ - '0');
        while (*b >= '0' && *b <= '9') y = y * 10 + (*b++ - '0');
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}

// ---- the test -------------------------------------------------------------------------
static int bad;

static const char *entry(const char *id, const char *file, const char *tags) {
    static char s[8][700];
    static int k;
    char *o = s[k++ % 8];
    snprintf(o, 700,
             "{\"id\":\"%s\",\"name\":\"%s\",\"version\":\"0.2.1\",\"tags\":[%s],"
             "\"download\":{\"name\":\"%s\",\"url\":\"https://example.invalid/%s\",\"size\":1000,"
             "\"sha256\":\"%064d\"}}",
             id, id, tags, file, file, 0);
    return o;
}

static void load(const char *before, const char *after) {
    char json[8192];
    snprintf(json, sizeof json, "{\"format\":1,%s\"plugins\":[%s,%s,%s,%s,%s,%s]%s}", before,
             entry("t.lobby", "LOBBY.CVP", "\"games\",\"online\""),
             entry("t.sys", "SYS.CVP", "\"consoles\""),
             entry("t.arc", "ARC.CVP", "\"arcade\",\"online\""),
             entry("t.none", "NONE.CVP", ""),
             entry("t.music", "MUSIC.CVP", "\"music\",\"computers\""),
             entry("parrotcart.updates", "UPDATES.CVP", "\"online\""), after);
    reg_start();
    // in two pieces, cut in the middle of the card_folders object or the plugins
    const uint32_t n = (uint32_t)strlen(json), half = n / 2;
    if (!reg_feed((const uint8_t *)json, half) || !reg_feed((const uint8_t *)json + half, n - half) || !reg_end()) {
        printf("  FAIL: the registry wasn't read: %s\n", json);
        bad++;
    }
}

static const char *folder_of(const char *id) {
    for (int i = 0; i < reg_n; i++)
        if (!strcmp(reg_plugins[i].id, id)) return reg_folders[reg_plugins[i].folder];
    return "(not there)";
}

static void want(const char *what, const char *id, const char *folder) {
    const char *got = folder_of(id);
    if (strcmp(got, folder)) {
        printf("  FAIL: %s: %s goes in %s, not %s\n", what, id, got, folder);
        bad++;
    }
}

static void card(int n) {
    memset(card_plugins, 0, sizeof card_plugins);
    card_n = n;
    snprintf(card_dirs[0], DIR_LEN, "/PLUGINS");
    snprintf(card_dirs[1], DIR_LEN, "/PLUGINS/MINE");
    card_ndirs = 2;
    snprintf(card_firmware, sizeof card_firmware, "1.21");
}

static void on_card(int i, int dir, const char *file, const char *id, const char *version) {
    card_plugin_t *p = &card_plugins[i];
    p->dir = (uint8_t)dir;
    snprintf(p->file, sizeof p->file, "%s", file);
    p->size = 1000;
    p->h.code = CVP_OK;
    snprintf(p->h.id, sizeof p->h.id, "%s", id);
    snprintf(p->h.version, sizeof p->h.version, "%s", version);
}

static const item_t *item_for(const char *id) {
    for (int i = 0; i < nitems; i++)
        if (items[i].reg >= 0 && !strcmp(reg_plugins[items[i].reg].id, id)) return &items[i];
    return NULL;
}

int main(void) {
    // 1. registry.json's own card_folders, after the plugins, with a folder
    //    of its own for online ones and none for consoles: it wins
    load("", ",\"card_folders\":{\"arcade\":\"/PLUGINS/ARCADE\",\"online\":\"/PLUGINS/NET\"}");
    want("the site's card_folders", "t.lobby", "/PLUGINS/NET");
    want("the site's card_folders", "t.sys", "/PLUGINS");
    want("the site's card_folders", "t.arc", "/PLUGINS/ARCADE");
    want("the site's card_folders", "t.none", "/PLUGINS");
    want("the site's card_folders", "t.music", "/PLUGINS");
    printf("  registry.json's card_folders followed (online in /PLUGINS/NET, no folder for consoles)\n");

    // 2. as the plugins site makes it now (before the plugins): online
    //    plugins have no folder of their own
    load("\"card_folders\":{\"arcade\":\"/PLUGINS/ARCADE\",\"consoles\":\"/PLUGINS/SYSTEMS\","
         "\"computers\":\"/PLUGINS/SYSTEMS\"},", "");
    want("the site's", "t.lobby", "/PLUGINS");
    want("the site's", "t.sys", "/PLUGINS/SYSTEMS");
    want("the site's", "t.arc", "/PLUGINS/ARCADE");
    want("the site's", "t.music", "/PLUGINS/SYSTEMS");
    want("the site's", "parrotcart.updates", "/PLUGINS");
    printf("  the plugins site's card_folders: online ones in /PLUGINS\n");

    // 3. no card_folders: the table built in
    load("", "");
    want("built in", "t.lobby", "/PLUGINS");
    want("built in", "parrotcart.updates", "/PLUGINS");
    want("built in", "t.sys", "/PLUGINS/SYSTEMS");
    want("built in", "t.arc", "/PLUGINS/ARCADE");
    want("built in", "t.none", "/PLUGINS");
    want("built in", "t.music", "/PLUGINS/SYSTEMS");
    printf("  no card_folders in registry.json: the table built in (online ones in /PLUGINS)\n");

    // 4. an empty card_folders: everything in /PLUGINS
    load("\"card_folders\":{},", "");
    want("empty", "t.lobby", "/PLUGINS");
    want("empty", "t.sys", "/PLUGINS");
    want("empty", "t.arc", "/PLUGINS");
    printf("  an empty card_folders: everything in /PLUGINS\n");

    // 5. folders that aren't under /PLUGINS, or aren't plain, are left out
    load("\"card_folders\":{\"games\":\"/ETC\",\"online\":\"/PLUGINS/../X\",\"arcade\":\"/PLUGINS/\","
         "\"consoles\":\"PLUGINS/SYSTEMS\",\"computers\":\"/PLUGINS/Big Games\",\"music\":\"/PLUGINSX\"},", "");
    want("bad folders", "t.lobby", "/PLUGINS");
    want("bad folders", "t.arc", "/PLUGINS");
    want("bad folders", "t.sys", "/PLUGINS");
    want("bad folders", "t.music", "/PLUGINS/Big Games");
    printf("  folders outside /PLUGINS or with .. in them are left out\n");

    // 6. the lists: Online Updater in /PLUGINS and an old Lobby in
    //    /PLUGINS/MINE are updates where they are; ARC, new, is to go in
    //    /PLUGINS/ARCADE, and a file of that name in /PLUGINS/MINE is no clash
    load("\"card_folders\":{\"arcade\":\"/PLUGINS/ARCADE\"},", "");
    card(3);
    on_card(0, 0, "UPDATES.CVP", "parrotcart.updates", "0.2.0");
    on_card(1, 1, "LOBBY.CVP", "t.lobby", "0.2.0");
    on_card(2, 1, "ARC.CVP", "t.other", "0.1.0");
    reg_compare();
    const item_t *u = item_for("parrotcart.updates"), *l = item_for("t.lobby"), *a = item_for("t.arc");
    if (!u || u->list != L_UPDATE || u->card != 0) printf("  FAIL: Online Updater in /PLUGINS isn't an update there\n"), bad++;
    if (!l || l->list != L_UPDATE || l->card != 1) printf("  FAIL: Lobby in /PLUGINS/MINE isn't an update there\n"), bad++;
    if (!a || a->list != L_FRESH || a->clash) printf("  FAIL: ARC isn't new, or clashes\n"), bad++;
    // the same file name in the folder it's to go in: a clash
    on_card(2, 1, "NONE.CVP", "t.other", "0.1.0");
    card_n = 3;
    load("\"card_folders\":{\"arcade\":\"/PLUGINS/ARCADE\"},", "");
    reg_compare();
    const item_t *c = item_for("t.none");
    const bool clash1 = !c || c->clash;
    snprintf(card_dirs[1], DIR_LEN, "/PLUGINS");
    on_card(2, 0, "NONE.CVP", "t.other", "0.1.0");
    reg_compare();
    const item_t *c2 = item_for("t.none");
    if (clash1) printf("  FAIL: NONE.CVP in /PLUGINS/MINE clashes with one for /PLUGINS\n"), bad++;
    if (!c2 || !c2->clash) printf("  FAIL: NONE.CVP in /PLUGINS doesn't clash\n"), bad++;
    printf("  updates stay where they are (/PLUGINS, /PLUGINS/MINE); a name taken in the plugin's folder is a clash\n");

    printf(bad ? "reg: FAILED\n" : "reg: all passed\n");
    return bad != 0;
}
