// test/arcade: lib/arcade as an arcade plugin uses it, on the console's
// model (test/run.sh arcade) and then in MAME. Not an example to copy as
// it is: a plugin for the Mac only, with a made-up board.
//
// It reads three made-up "ROMs" (test/run.sh writes them: 256, 64 and 16
// bytes made by a formula, never a game's), each known by its size and
// CRC-32 (arcroms.h), as an arcade plugin with NEEDS /ARCADE/arctest.zip
// does (arc_roms_need): from the set the menu found (PC_NEED0) and the
// rest of its folder, or without one from /ARCADE/arctest.zip and its
// folder, then /ARCTEST, loose or zipped, and /ARCTEST.ZIP. Without them,
// it says which are missing, as an arcade plugin does, and that the
// menu's set was the wrong one (cvsd_need_bad). With them, it runs a "board" of 3.072 MHz with a
// VBLANK 60 times a second (arcrun.h): its picture, a bar that moves a
// pixel a frame over a still background, is drawn 8 pixels at a time
// (arcscreen.h), and its sound, a 440 Hz tone, goes out as samples
// through the DAC (arcdac.h), in lists that run back to back. Keypad *
// is the coin (arcrun.h's switch).
//
//   note "ARC 3 ROMs 1 coin 60/s 0 late"   the ROMs, the coins, pictures a
//                                          second, lists run again (arcrun.h)
//   note "ARC: 2 of 3 ROMs missing: b.2"
//
// Built with ARC_TEST_SLOW, it stops for 40 ms after every 10th of its
// first 100 lists, so the console runs some lists again, and its note's
// count must be the model's.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "arcade/arcdac.h"
#include "arcade/arclist.h"
#include "arcade/arcroms.h"
#include "arcade/arcrun.h"
#include "arcade/arcscreen.h"
#include "cvframes.h"
#include "cvinput.h"
#include "cvsd.h"
#include "font8.h"                      // the menu's 8x8 font, ASCII 32-95
#include "gbkernel.h"
#include "handoff.h"

#ifndef CVPLUGIN_NEED0                  // (cvcart_plugin's NEEDS would define it; this test has no CMakeLists.txt)
#define CVPLUGIN_NEED0 "/ARCADE/arctest.zip"
#endif

#define BOARD_HZ 3072000u
#define VBLANK_CYCLES (BOARD_HZ / 60)

static arc_screen_t screen;
static arc_dac_t dac;
static arc_run_t run;
static arc_coin_t coin;
#ifdef ARC_TEST_HEAL
static arc_heal_t heal;                 // (test/run.sh arcade-heal: tools/mame-heal.sh on its lists)
#endif
static uint8_t list[CVF_LIST_MAX];
static uint8_t px[ARC_W * ARC_H];
static fs_t fs;
static uint8_t buf[4096];

// ---- the ROMs: bytes by a formula, known by size and CRC-32 ---------------------------
static uint8_t rom_a[256], rom_b[64], rom_c[16];
static uint8_t want_a[256], want_b[64], want_c[16];
static arc_rom_t roms[3] = {{"a.1", 256, 0, rom_a}, {"b.2", 64, 0, rom_b}, {"c.3", 16, 0, rom_c}};
static void make_roms(void) {
    // the same formula as test/run.sh's
    for (int i = 0; i < 256; i++) want_a[i] = (uint8_t)((i * 7) ^ (i >> 3));
    for (int i = 0; i < 64; i++) want_b[i] = (uint8_t)(i * 13 + 1);
    for (int i = 0; i < 16; i++) want_c[i] = (uint8_t)(0xA0 + i);
    roms[0].crc = arc_crc32(0, want_a, 256);
    roms[1].crc = arc_crc32(0, want_b, 64);
    roms[2].crc = arc_crc32(0, want_c, 16);
}

// ---- the console -------------------------------------------------------------------
// between the card's sectors: the console is served all along, and without
// this the model's clock comes to the first list with 300 ms gone at once
static void tick(void) { cvf_task(time_us_32()); }

static arc_late_t late;
static void send(size_t n) {
    while (!cvf_publish(list, n)) cvf_task(time_us_32());
    arc_late_published(&late);
    cvf_task(time_us_32());
}

static void text(int col, int row, const char *s, uint8_t colour) {
    for (; *s; s++, col++)
        for (int r = 0; r < 8; r++) {
            const int c = *s >= 32 && *s < 96 ? *s : '?';
            for (int i = 0; i < 8; i++) px[(row * 8 + r) * ARC_W + col * 8 + i] = (font8[c - 32][r] >> (7 - i) & 1) ? colour : ARC_BLACK;
        }
}

// a message, sent in plain lists until the console has it, then on, forever
static void __attribute__((noreturn)) stop(const char *l1, const char *l2, const char *note) {
    memset(px, ARC_BLACK, sizeof px);
    text(2, 2, "ARCADE TEST", 15);
    text(2, 5, l1, 14);
    text(2, 6, l2, 14);
    arc_screen_canvas(&screen, px);
    cvf_note(note);
    uint8_t psg[10];
    const int np = arc_dac_silence(&dac, psg);
    for (;;) send(arc_screen_plain_list(&screen, list, psg, np));
}

// ---- the "board" ----------------------------------------------------------------------
static uint64_t board_t;                // its cycles
static uint32_t frames;                 // its VBLANKs
static uint32_t keep[2];                // the picture's state at a VBLANK: the frame
static double phase;

static void board_run_to(uint64_t t) {
    while ((board_t / VBLANK_CYCLES + 1) * VBLANK_CYCLES <= t) {
        board_t = (board_t / VBLANK_CYCLES + 1) * VBLANK_CYCLES;
        frames++;
        keep[arc_run_vblank(&run, board_t)] = frames;
    }
    board_t = t;
}

// the picture at frame f: a still background in two colours a run, and a
// bar 8 lines high that moves a pixel a frame
static void draw(uint32_t f) {
    const int x0 = (int)(f % 240), y0 = 96;
    for (unsigned band = 11; band <= 13; band++) {
        for (int y = (int)band * 8; y < (int)band * 8 + 8; y++)
            for (int cx = 0; cx < 32; cx++) {
                uint8_t c[8];
                for (int i = 0; i < 8; i++) {
                    const int x = cx * 8 + i;
                    c[i] = y >= y0 && y < y0 + 8 && x >= x0 && x < x0 + 16 ? 11 : ((x + y) & 8) ? 4 : 5;
                }
                arc_screen_span(&screen, (unsigned)(band * 256 + (unsigned)cx * 8 + (unsigned)(y & 7)), c);
            }
        arc_screen_band(&screen, band);
    }
    arc_screen_done(&screen);
}

int main(void) {
    static const cvf_config_t cfg = {gbkernel_bin, GBKERNEL_BIN_LEN, handoff_bin, HANDOFF_BIN_LEN};
    cvf_start(&cfg);
    arc_screen_init(&screen);
    arc_dac_init(&dac);
#ifdef ARC_TEST_HEAL
    arc_heal_init(&heal);
#endif
    make_roms();
    if (!cvsd_card_in() || !cvsd_init() || fs_mount(&fs, cvsd_read) != FS_OK) stop("NO CARD", "", "ARC: no card");
    bool menu;
    const uint32_t found = arc_roms_need(&fs, 0, CVPLUGIN_NEED0, "/ARCTEST", "/ARCTEST.ZIP", roms, 3, buf, sizeof buf, tick, &menu);
    if (found != ARC_ROMS_ALL(3)) {
        if (menu) cvsd_need_bad(0);     // the menu asks for another set next time
        const char *first;
        const int missing = arc_roms_missing(roms, 3, found, &first);
        static char line[40], note[48];
        snprintf(line, sizeof line, "%d OF 3 MISSING", missing);
        snprintf(note, sizeof note, "ARC: %d of 3 ROMs missing: %s", missing, first);
        stop("PUT THE ROMS IN /ARCTEST", line, note);
    }
    if (memcmp(rom_a, want_a, 256) || memcmp(rom_b, want_b, 64) || memcmp(rom_c, want_c, 16))
        stop("THE ROMS CAME OUT WRONG", "", "ARC: ROMs wrong");

    // the background once, then the game
    memset(px, ARC_BLACK, sizeof px);
    text(2, 2, "ARCADE TEST", 15);
    for (int y = 88; y < 112; y++)
        for (int x = 0; x < ARC_W; x++) px[y * ARC_W + x] = ((x + y) & 8) ? 4 : 5;
    arc_screen_canvas(&screen, px);
    arc_run_start(&run, board_t, ARC_CYCLES_Q16(BOARD_HZ), 2600, 4);
    uint32_t coins = 0, pics = 0, t_note = time_us_32();
    bool was = false;
    arc_late_start(&late, cvf_frames(), cvf_waiting());
    for (;;) {
        uint8_t joy, fire, lines;
        cvf_input(&joy, &fire, &lines);
        const bool closed = arc_coin(&coin, cvin_decode_key(lines) == CVIN_STAR);
        if (closed && !was) coins++;
        was = closed;
        board_run_to(arc_run_next(&run));
#ifdef ARC_TEST_HEAL
        const int k = arc_run_picture(&run, arc_heal_busy(&heal, &screen));
#else
        const int k = arc_run_picture(&run, screen.dirty);
#endif
        if (k >= 0) draw(keep[k]);
        int16_t s[ARC_PCM_N];
        const double step = 2 * 3.14159265358979 * 440.0 * 256.0 / ARC_PCM_RATE_Q8;
        for (int i = 0; i < ARC_PCM_N; i++, phase += step) s[i] = (int16_t)(9000 * sin(phase));
        phase = fmod(phase, 2 * 3.14159265358979);
#ifdef ARC_TEST_HEAL
        arc_heal_tables(&heal, &screen, 32);
        send(arc_heal_list(&heal, &screen, list, arc_screen_pcm_list(&screen, list, arc_dac_samples(&dac, s, ARC_PCM_N))));
#else
        send(arc_screen_pcm_list(&screen, list, arc_dac_samples(&dac, s, ARC_PCM_N)));
#endif
#ifdef ARC_TEST_SLOW
        static uint32_t lists;
        if (++lists <= 100 && lists % 10 == 0) busy_wait_us(40000);
#endif
        if (time_us_32() - t_note >= 1000000) {
            static char note[80];
            // (the menu shows 32 characters of it)
            snprintf(note, sizeof note, "ARC 3 ROMs %lu coin%s %lu/s %lu late", (unsigned long)coins, coins == 1 ? "" : "s",
                     (unsigned long)(run.pictures - pics), (unsigned long)arc_late(&late, cvf_frames(), cvf_waiting()));
            cvf_note(note);
            pics = run.pictures;
            t_note += 1000000;
        }
    }
}
