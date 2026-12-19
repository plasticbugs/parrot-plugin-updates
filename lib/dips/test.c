// lib/dips's smoke test (lib/test.sh): the page's keys, MAME's conditions,
// the page's lines, and the card's file.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dips/dips.h"

// Dig Dug's, as tools/mkdips.py makes them (some settings left out): a
// condition on Lives, a switch on each port, one bit hidden (DSWB 0x04)
static const dips_switch_t sw[] = {
    {"BONUS LIFE", 0, 0x38, 0, 4},
    {"LIVES", 0, 0xc0, 4, 4},
    {"DIFFICULTY", 1, 0x03, 8, 4},
};
static const dips_option_t opt[] = {
    {0x18, 0 | DIPS_NE, 0xc0, 0xc0, "20K AND 60K ONLY"},
    {0x38, 0 | DIPS_NE, 0xc0, 0xc0, "10K ONLY"},
    {0x18, 0, 0xc0, 0xc0, "20K ONLY"},
    {0x38, 0, 0xc0, 0xc0, "30K ONLY"},
    {0x00, DIPS_ALWAYS, 0, 0, "1"},
    {0x40, DIPS_ALWAYS, 0, 0, "2"},
    {0x80, DIPS_ALWAYS, 0, 0, "3"},
    {0xc0, DIPS_ALWAYS, 0, 0, "5"},
    {0x00, DIPS_ALWAYS, 0, 0, "EASY"},
    {0x02, DIPS_ALWAYS, 0, 0, "MEDIUM"},
    {0x01, DIPS_ALWAYS, 0, 0, "HARD"},
    {0x03, DIPS_ALWAYS, 0, 0, "HARDEST"},
};
static const dips_game_t game = {"DIG DUG", "digdug", 2, 3, 0, {0x99, 0x24}, {0xf8, 0x03}, sw, opt};

// Dragon's Lair's Difficulty, as MAME has it: three "EASY"s in mode 2,
// HARD and three in mode 1 (port 0's 0x04)
static const dips_switch_t dl_sw[] = {
    {"DIFF MODE", 0, 0x04, 0, 2},
    {"DIFFICULTY", 1, 0x90, 2, 8},
};
static const dips_option_t dl_opt[] = {
    {0x04, DIPS_ALWAYS, 0, 0, "MODE 1"},
    {0x00, DIPS_ALWAYS, 0, 0, "MODE 2"},
    {0x00, 0, 0x04, 0x00, "INCREASE AFTER 5"},
    {0x10, 0, 0x04, 0x00, "INCREASE AFTER 9"},
    {0x80, 0, 0x04, 0x00, "EASY"},
    {0x90, 0, 0x04, 0x00, "EASY"},
    {0x00, 0, 0x04, 0x04, "HARD"},
    {0x10, 0, 0x04, 0x04, "EASY"},
    {0x80, 0, 0x04, 0x04, "EASY"},
    {0x90, 0, 0x04, 0x04, "EASY"},
};
static const dips_game_t dl_game = {"DRAGON'S LAIR", "dlair", 2, 2, 0, {0x00, 0x10}, {0x04, 0x90}, dl_sw, dl_opt};

static int fails;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            fprintf(stderr, "dips test: line %d: %s\n", __LINE__, #c);   \
            fails++;                                                     \
        }                                                                \
    } while (0)

static char screen[24][33];
static uint8_t colours[24];
static void text(void *ctx, int col, int row, const char *s, uint8_t colour) {
    (void)ctx;
    CHECK(row >= 0 && row < 24 && col >= 0 && col + (int)strlen(s) <= 32);
    memcpy(&screen[row][col], s, strlen(s));
    colours[row] = colour;
}
static bool shows(int row, const char *s) { return strstr(screen[row], s) != NULL; }

// a key pressed for one list, then let go for one
static int tap(dips_t *d, unsigned k) {
    const int r = dips_step(d, k);
    dips_step(d, 0);
    return r;
}

int main(void) {
    static dips_t d;
    dips_init(&d, &game);
    CHECK(d.port[0] == 0x99 && d.port[1] == 0x24);
    CHECK(dips_port(&d, 1, 0xff) == 0xfc);          // the page's bits, the rest the board's
    CHECK(!strcmp(dips_label(&d, 0, d.port), "20K AND 60K ONLY"));

    // the keys as every plugin gives them
    CHECK(dips_keys(true, false, false, true, false, 5, 0, false) == (DIPS_UP | DIPS_RIGHT | DIPS_ZERO));
    CHECK(dips_keys(false, false, false, false, true, -1, 3, false) == (DIPS_OK | DIPS_KEY));
    CHECK(dips_keys(false, false, false, false, false, -1, -1, true) == DIPS_KEY);
    // closed: the game; the key opens it once, held it does nothing more
    CHECK(dips_step(&d, 0) == DIPS_GAME);
    CHECK(dips_step(&d, DIPS_OK) == DIPS_GAME);
    CHECK(dips_step(&d, DIPS_KEY | DIPS_OK) == DIPS_OPENED && d.open && d.dirty);
    CHECK(dips_step(&d, DIPS_KEY | DIPS_OK) == DIPS_PAGE);     // still held: not closed
    CHECK(dips_step(&d, 0) == DIPS_PAGE);

    // the page: title, cursor, labels, keys
    for (int r = 0; r < 24; r++) memset(screen[r], '.', 32), screen[r][32] = 0;
    dips_draw(&d, text, NULL);
    CHECK(!d.dirty);
    CHECK(shows(1, "DIG DUG SETTINGS") && colours[1] == 11);
    CHECK(screen[3][1] == '*' && shows(3, "BONUS LIFE") && shows(3, "20K AND 60K ONLY") && colours[3] == 11);
    CHECK(shows(5, "LIVES") && shows(5, " 3") && colours[5] == 15);  // three switches: every other row
    CHECK(!shows(18, "CHANGES"));
    CHECK(shows(22, "FIRE OR 3"));
    for (int r = 0; r < 24; r++) CHECK(strlen(screen[r]) == 32 && !strchr(screen[r], '.'));

    // down to Lives, right to 5: Bonus Life's label follows MAME's condition
    CHECK(tap(&d, DIPS_DOWN) == DIPS_PAGE && d.line == 1 && d.dirty);
    tap(&d, DIPS_RIGHT);
    CHECK((d.edit[0] & 0xc0) == 0xc0 && d.port[0] == 0x99);
    CHECK(!strcmp(dips_label(&d, 0, d.edit), "20K ONLY"));
    dips_draw(&d, text, NULL);
    CHECK(shows(3, "20K ONLY") && shows(18, "CHANGES START THE GAME AGAIN"));
    CHECK(shows(19, "NOT SAVED"));                  // no file to keep it in (dips_load() not called)
    // every line clear of the TV's edges (columns 1-30), with the longest title too
    for (int r = 0; r < 24; r++) CHECK(screen[r][0] == ' ' && screen[r][31] == ' ');
    {
        static dips_game_t lg;
        lg = game;
        lg.title = "ABCDEFGHIJKLMNOPQRST";
        CHECK(strlen(lg.title) == DIPS_TITLE_MAX);
        const dips_game_t *was = d.g;
        d.g = &lg;
        dips_draw(&d, text, NULL);
        d.g = was;
        CHECK(shows(1, "QRST SETTINGS") && screen[1][31] == ' ');
    }
    d.kept = true;
    dips_draw(&d, text, NULL);
    CHECK(!shows(19, "NOT SAVED"));
    tap(&d, DIPS_RIGHT);                            // wraps round to 1
    CHECK((d.edit[0] & 0xc0) == 0x00);
    tap(&d, DIPS_LEFT);
    CHECK((d.edit[0] & 0xc0) == 0xc0);

    // up wraps to the last switch; held, it repeats
    tap(&d, DIPS_UP);
    tap(&d, DIPS_UP);
    CHECK(d.line == 2);
    int n = 0;
    for (int i = 0; i < 40; i++) n += dips_step(&d, DIPS_RIGHT) == DIPS_PAGE;
    dips_step(&d, 0);
    CHECK(n == 40 && (d.edit[1] & 3) == 0x01);       // once, then at 20 and every 5: 6 turns from EASY: HARD
    // the factory's settings, then Lives 5 again
    tap(&d, DIPS_ZERO);
    CHECK(d.edit[0] == 0x99 && d.edit[1] == 0x24);
    d.line = 1;
    tap(&d, DIPS_LEFT);
    CHECK((d.edit[0] & 0xc0) == 0x80 - 0x40);        // 3 -> 2
    tap(&d, DIPS_RIGHT);                            // 2 -> 3 -> 5
    tap(&d, DIPS_RIGHT);
    CHECK((d.edit[0] & 0xc0) == 0xc0);

    // closed with fire: when it's let go, so the game doesn't see it (a jump)
    CHECK(dips_step(&d, DIPS_OK) == DIPS_PAGE && d.open);
    for (int i = 0; i < 30; i++) CHECK(dips_step(&d, DIPS_OK | DIPS_RIGHT) == DIPS_PAGE);   // held: still up, no turns
    CHECK((d.edit[0] & 0xc0) == 0xc0 && d.port[0] == 0x99);
    CHECK(dips_step(&d, DIPS_RIGHT) == DIPS_CHANGED && !d.open && d.port[0] == 0xd9);  // the stick may stay held
    CHECK(dips_step(&d, DIPS_OK) == DIPS_GAME && !d.open);                               // fire again: the game's
    CHECK(dips_step(&d, 0) == DIPS_GAME);
    CHECK(dips_port(&d, 0, 0x00) == 0xd8);           // (bits 0-2, Coin B, aren't in this table)
    // opened and closed with the key, nothing changed: closed when the key
    // and fire, pressed with it, are both let go
    CHECK(tap(&d, DIPS_KEY) == DIPS_OPENED);
    CHECK(dips_step(&d, DIPS_KEY) == DIPS_PAGE);
    CHECK(dips_step(&d, DIPS_KEY | DIPS_OK) == DIPS_PAGE);
    CHECK(dips_step(&d, DIPS_OK) == DIPS_PAGE && d.open);
    CHECK(dips_step(&d, 0) == DIPS_SAME && !d.open);

    // the file: round trip, a bad check, another game's port count, hidden bits kept
    uint8_t f[DIPS_FILE];
    dips_encode(&d, f);
    CHECK(!memcmp(f, "DIPS\x01\x02\xd9\x24", 8));
    static dips_t e;
    dips_init(&e, &game);
    CHECK(dips_decode(&e, f) && e.port[0] == 0xd9 && e.edit[0] == 0xd9 && e.port[1] == 0x24);
    f[7] ^= 0x04;                                   // a hidden bit, with the check made again
    uint8_t g[DIPS_FILE];
    memcpy(g, f, sizeof g);
    f[7] ^= 0x04;
    {
        static dips_t t;
        dips_init(&t, &game);
        t.port[0] = 0xd9;
        t.port[1] = 0x20;
        dips_encode(&t, g);
        dips_init(&e, &game);
        CHECK(dips_decode(&e, g) && e.port[1] == 0x24);
    }
    f[6] ^= 1;
    dips_init(&e, &game);
    CHECK(!dips_decode(&e, f) && e.port[0] == 0x99);
    f[6] ^= 1;
    f[5] = 3;
    CHECK(!dips_decode(&e, f));
    memset(f, 0, sizeof f);
    CHECK(!dips_decode(&e, f));

    // a press always changes what the page shows: the repeated EASYs are passed over
    {
        static dips_t l;
        dips_init(&l, &dl_game);
        tap(&l, DIPS_KEY);
        tap(&l, DIPS_DOWN);
        const char *seen[4];
        for (int i = 0; i < 4; i++) {
            tap(&l, DIPS_RIGHT);
            seen[i] = dips_label(&l, 1, l.edit);
        }
        CHECK(!strcmp(seen[0], "EASY") && l.edit[1] == 0x80 &&                  // 9 -> EASY -> 5 -> 9 -> EASY
              !strcmp(seen[1], "INCREASE AFTER 5") && !strcmp(seen[2], "INCREASE AFTER 9") &&
              !strcmp(seen[3], "EASY"));
        tap(&l, DIPS_UP);
        tap(&l, DIPS_RIGHT);                                                     // mode 1: 0x80 is EASY there too
        CHECK(l.edit[0] == 0x04 && l.edit[1] == 0x80 && !strcmp(dips_label(&l, 1, l.edit), "EASY"));
        tap(&l, DIPS_DOWN);
        tap(&l, DIPS_RIGHT);
        CHECK(l.edit[1] == 0x00 && !strcmp(dips_label(&l, 1, l.edit), "HARD"));
        tap(&l, DIPS_LEFT);
        CHECK(!strcmp(dips_label(&l, 1, l.edit), "EASY") && l.edit[1] == 0x90);
    }

    if (fails) {
        fprintf(stderr, "dips test: %d failed\n", fails);
        return 1;
    }
    printf("dips: the page's keys, conditions, lines and file OK\n");
    return 0;
}
