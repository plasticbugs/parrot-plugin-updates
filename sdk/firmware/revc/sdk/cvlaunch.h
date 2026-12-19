// cvlaunch.h -- the launch and return blocks: what the menu (sdplayer) tells
// a plugin it starts, and what a plugin tells the menu when it goes back.
//
// 1K of SRAM at CVL_ADDR, which no firmware's .bss reaches (sdplayer's link
// checks: reserve.ld), so it survives the bootrom's chain_image and a
// watchdog reboot. A cold boot leaves garbage there: a block counts only with
// its magic, its size and its CRC right.
//
//   the menu, starting a plugin   CVL_LAUNCH: the plugin's ID, the file to
//                                 open (or none), and where the menu was
//   the plugin, going back        CVL_RETURN: the same block, with a note
//                                 for the menu's bottom line (or none)
//
// The menu reads it once, at boot, and clears it. A plugin that reboots into
// the menu without writing CVL_RETURN leaves CVL_LAUNCH there, which brings
// the menu back where it was all the same.
//
// The file: its path as the menu shows it ('?' for a character outside
// ASCII, so fs_find() may not find it), and its first cluster, size and
// layout, which open it directly (cvsd_open_launched(), cvsd.h).
//
// The needs block (firmware 1.11), after it in the same 1K: the files the
// plugin's header says it needs (mkcvp.py --needs), as the menu found them
// (needs.h), for the launch with the same seq. A plugin that finds one is
// the wrong file (an arcade set without the game's ROMs) sets its bit in
// `bad` before it goes back (cvn_bad), and the menu asks for another the
// next time it starts. Older menus write no needs block (cvn_of: NULL).
// A plugin uses them through cvsd.h (cvsd_need, cvsd_need_bad).
//
// The pad table's place (firmware 1.17): the last 8 bytes of the 1K, after
// the needs block, say where the firmware's pad table (cvpadtab.h) is in
// flash. The menu writes them with each launch and says so with api 2
// (CVL_API_PADS); an older menu writes api 1 and leaves them alone (garbage,
// or an older launch's). A plugin believes them only with api 2, and only
// once the table there checks out (magic, format and CRC-32: cvpt_check).
// Older plugins read neither api nor these bytes.
//
// Portable C, header-only: the firmware, the plugins and the host tests use it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define CVL_ADDR    0x2007EC00u
#define CVL_SIZE    0x400u
#define CVL_LAUNCH  0x314C5643u            // "CVL1"
#define CVL_RETURN  0x31525643u            // "CVR1"
#define CVL_API     2                      // 1: before the pad table's place (CVT_OFF)
#define CVL_API_PADS 2

// where the menu comes back to: the card's folder back_dir; Home; the
// Plugin Manager (back_dir its folder, "/PLUGINS/GAMES"); a group on Home
// (back_dir its folder, "/PLUGINS" for Apps). back_row and back_index: the
// entry the bar was on.
enum { CVL_BACK_CARD, CVL_BACK_HOME, CVL_BACK_PLUGINS, CVL_BACK_GROUP, CVL_BACK_PIN, CVL_BACK_LIST };
// (1.18) CVL_BACK_PIN: Home, the bar on the pin of the plugin started.
// CVL_BACK_LIST: the game list the plugin opened (a pin's, or a folder
// row's plugin that needs a game): the card's folder the file is in, the
// bar on back_row of entry back_index; back_dir where the list came from,
// "" for the plugin's pin on Home, or the group's folder ("/PLUGINS" for
// Apps). An older menu goes to the card's folder back_dir for either.

typedef struct {
    uint32_t magic, api, size;             // size: sizeof(cvl_t)
    uint32_t seq;                          // a new one each launch
    char plugin[33];                       // the plugin's ID ("parrotcart.psgsynth")
    uint8_t file_contig;                   // exFAT NoFatChain: the file's clusters are consecutive
    uint8_t back;                          // CVL_BACK_*
    uint8_t back_row;                      // the row the bar was on
    uint32_t back_index;                   // the entry (in the folder or group: page * 19 + row)
    uint64_t file_size;
    uint32_t file_clus;                    // its first cluster (0: an empty file)
    char path[256];                        // the file to open, "/NES/Mega Man 2.nes"; "" for none
    char back_dir[256];                    // the folder ("" the root); see CVL_BACK_*
    char note[33];                         // CVL_RETURN: the menu's bottom line, once ("" for none)
    uint8_t flags;                         // CVL_F_* (1.18; older menus leave 0)
    uint8_t pad[2];
    uint32_t crc;                          // CRC-32 of all before it
} cvl_t;
_Static_assert(sizeof(cvl_t) <= CVL_SIZE, "the block fits its 1K");
_Static_assert(offsetof(cvl_t, crc) % 4 == 0, "the CRC is a word");

// CVL_CRC: the CRC the functions below use. cvl_crc unless a file defines
// its own before it includes this: sdk/cvneed.c's is one function built
// for size, as cvl_crc inlined and unrolled at -O3 costs over 500 bytes of
// a plugin's RAM in each function that checks or seals a block.
#ifndef CVL_CRC
#define CVL_CRC cvl_crc
#endif
static inline uint32_t cvl_crc(const void *p, size_t n) {   // CRC-32 (IEEE), bit by bit: 1K once a launch
    const uint8_t *b = (const uint8_t *)p;
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *b++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

static inline void cvl_seal(cvl_t *b) {    // the size, then the CRC
    b->size = sizeof *b;
    b->crc = CVL_CRC(b, offsetof(cvl_t, crc));
}

static inline bool cvl_ok(const cvl_t *b) {
    return (b->magic == CVL_LAUNCH || b->magic == CVL_RETURN) && b->size == sizeof *b &&
           b->crc == CVL_CRC(b, offsetof(cvl_t, crc)) && !b->plugin[32] && !b->path[255] && !b->back_dir[255] &&
           !b->note[32];
}

// ---- the needs block ----------------------------------------------------------------
#define CVN_OFF     0x280u                 // from CVL_ADDR
#define CVN_MAGIC   0x314E5643u            // "CVN1"
#define CVN_NEEDS   4                      // (plugins.h's CVP_NEEDS)
#define CVN_PATHS   296                    // the paths' bytes, each with its 0

typedef struct {
    uint32_t magic, size;                  // size: sizeof(cvn_t)
    uint32_t seq;                          // the launch block's
    uint8_t n;                             // the needs, in the header's order (all found: the menu asks first)
    uint8_t bad;                           // CVL_RETURN: bit k, need k's file was the wrong one
    uint8_t contig[CVN_NEEDS];             // each file's: exFAT NoFatChain
    uint8_t pad[2];
    uint64_t file_size[CVN_NEEDS];
    uint32_t file_clus[CVN_NEEDS];         // first clusters (0: an empty file)
    char paths[CVN_PATHS];                 // n paths, "/MAME/dkong.zip", one after another, each with its 0
    uint32_t crc;                          // CRC-32 of all before it
} cvn_t;
_Static_assert(sizeof(cvl_t) <= CVN_OFF, "the launch block ends before the needs block");
_Static_assert(CVN_OFF + sizeof(cvn_t) <= CVL_SIZE, "the needs block fits the 1K");
_Static_assert(offsetof(cvn_t, crc) % 4 == 0, "the CRC is a word");

static inline void cvn_seal(cvn_t *n) {
    n->size = sizeof *n;
    n->crc = CVL_CRC(n, offsetof(cvn_t, crc));
}

// need k's path in n ("" if there's none), and the end of its paths' bytes
static inline const char *cvn_path(const cvn_t *n, int k) {
    const char *s = n->paths;
    if (k < 0 || k >= n->n) return "";
    while (k--)
        while (*s++) ;
    return s;
}

// the needs block that goes with the launch block b (both checked), or NULL
static inline cvn_t *cvn_of(const cvl_t *b, cvn_t *n) {
    if (!cvl_ok(b) || n->magic != CVN_MAGIC || n->size != sizeof *n || n->seq != b->seq || n->n > CVN_NEEDS ||
        n->crc != CVL_CRC(n, offsetof(cvn_t, crc)))
        return NULL;
    int left = n->n;                       // its n paths, each ending inside the bytes
    for (size_t at = 0; left && at < CVN_PATHS; at++)
        if (!n->paths[at]) left--;
    return left ? NULL : n;
}

// ---- the pad table's place -------------------------------------------------------------
#define CVT_OFF     0x3F8u                 // from CVL_ADDR: the 1K's last 8 bytes

typedef struct {
    uint32_t at;                           // the table's offset in flash (from its start) | its format << 24
    uint32_t crc;                          // its CRC-32, as its header has it
} cvt_t;
_Static_assert(CVN_OFF + sizeof(cvn_t) <= CVT_OFF, "the needs block ends before the pad table's place");
_Static_assert(CVT_OFF + sizeof(cvt_t) == CVL_SIZE, "the pad table's place ends the 1K");

// the pad table's flash offset for the launch block b, or 0 (an older menu,
// no table, a block that isn't one); *format and *crc what it says of it
static inline uint32_t cvt_of(const cvl_t *b, const cvt_t *t, uint8_t *format, uint32_t *crc) {
    if (b->api < CVL_API_PADS || (b->magic != CVL_LAUNCH && b->magic != CVL_RETURN) || !t->at) return 0;
    *format = (uint8_t)(t->at >> 24);
    *crc = t->crc;
    return t->at & 0xFFFFFFu;
}

// a plugin, going back: the block it was launched with, now a return, with a
// note for the menu (NULL: none). Then the plugin reboots into the menu.
static inline void cvl_return(cvl_t *b, const char *note) {
    b->magic = CVL_RETURN;
    memset(b->note, 0, sizeof b->note);
    if (note) strncpy(b->note, note, sizeof b->note - 1);
    cvl_seal(b);
}

// flags: the menu's settings for the plugin (firmware 1.18)
#define CVL_F_LIGHT_OFF  1u                // the cart's LED stays dark (About this cart: Light Off)

// A plugin at its start: does the menu that started it want the LED dark?
// The magic and the size only, no CRC (a plugin's code is in its RAM, and
// cvl_crc costs 500 bytes where it's inlined): enough for a light. An older
// menu leaves the flags 0, and so the LED as it always was.
static inline bool cvl_light_off(const cvl_t *b) {
    return (b->magic == CVL_LAUNCH || b->magic == CVL_RETURN) && b->size == sizeof *b && (b->flags & CVL_F_LIGHT_OFF);
}

// On the cart: the blocks themselves (a host test has its own)
#ifndef CVL_BLOCK
#define CVL_BLOCK ((cvl_t *)CVL_ADDR)
#endif
#ifndef CVN_BLOCK
#define CVN_BLOCK ((cvn_t *)(CVL_ADDR + CVN_OFF))
#endif
#ifndef CVT_BLOCK
#define CVT_BLOCK ((cvt_t *)(CVL_ADDR + CVT_OFF))
#endif

