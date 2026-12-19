// cvpadtab.h -- the pad table: USB game pads described as data. The cart's
// firmware carries the table and tells each plugin it starts where it is
// (cvlaunch.h, the last 8 bytes of the launch 1K), so a new pad needs a
// firmware update, not a new build of every plugin. cvpad.c reads a pad the
// table has with this interpreter, before its built-in drivers (swpro.c,
// sw2pro.c, xinput.c, hidpad.c), which stay for pads the table hasn't got
// and for firmware that has no table.
//
// The table's source is sdk/padtable.txt; sdk/mkpadtable.py turns it into
// the binary below (and back, --dump). The menu has it in its flash; a
// plugin reads it there in place (through the uncached, untranslated XIP
// window), checking its magic, format and CRC-32 first. Only the input part
// of a pad's entry (at most CVPT_IN_MAX bytes) is copied, into the pad's
// slot, as it is read at every report.
//
// The binary, all numbers little-endian:
//
//   header (CVPT_HDR bytes)
//     0  "PADT"
//     4  format (CVPT_FORMAT): a reader that doesn't know it takes no entry
//     5  the header's length: the entries start there
//     6  entries (u16)
//     8  the table's length, header included (u32)
//    12  CRC-32 (IEEE) of the bytes from 16 to the end (u32)
//    16  revision of the list (u16), for a screen
//    18  flags (u16, 0; CVPT_T_USER: entries from a card file come first)
//
//   an entry
//     0  its length, these 2 bytes included: a reader skips by it
//     2  need: the interpreter version it needs; a reader with less skips it
//     3  flags: CVPT_F_LIVE (read at rest from the moment it is mounted)
//     4  VID, 6 PID, 8 bcdDevice low, 10 bcdDevice high (0, FFFF: any)
//    12  the HID interface its reports come on (FF: any)
//    13  the vendor interface for vout/vin (FF: none)
//    14  starts before it is given up on (0: 255)
//    15  the name's length, its 0 included (at most CVPT_NAME_MAX)
//    16  a reply's or a send's limit, ms (u16)
//    18  started, no report this long starts it again, ms (u16; 0: never)
//    20  the input part's length (at most CVPT_IN_MAX)
//    21  0
//    22  the start's length (u16)
//    24  the name (upper case, ending in 0), the input part, the start
//
//   Both parts are ops: [code][n][n bytes]. A reader that meets a code it
//   doesn't know skips the entry, unless the code has CVPT_OP_OPTIONAL, which
//   it passes over.
//
//   the start, run in order, one op at a time from the pads' task
//     SEND  ep, light, [8 patterns if light != FF], bytes
//           ep: CVPT_EP_VOUT the vendor interface's OUT endpoint (bulk or
//           interrupt), _HID_OUT an output report (bytes[0] its ID, 0 none),
//           _FEATURE a feature report (SET_REPORT, bytes[0] its ID), _CTRL a
//           control request (bytes[0..7] the setup, then its data). light:
//           the byte that takes the player's pattern (the slot: 1, 2 ...)
//     WAIT  src, min length, (offset, byte) pairs: the reply that has them.
//           src: CVPT_SRC_VIN the vendor interface's IN endpoint, _HID a
//           report on the HID interface, _CTRL a control request's data.
//           Another reply is counted (stray) and waited past. None by the
//           limit: the start begins again from its first op.
//     DELAY ms (u16)
//     CAL   stick (0 left, 1 right), layout, at, flags, centre lo, hi, span
//           lo, hi (u16s), then (offset, byte) pairs: the WAIT's reply, when
//           it has the pairs and the layout's bytes at `at` are within the
//           limits, gives the stick its centre and spans. CVPT_CAL_REQUIRED:
//           when it doesn't, the stick counts as not calibrated (its centre
//           and spans stay what they were). CALs follow their WAIT.
//           Layout CVPT_LAYOUT_NSW12: 9 bytes, x then y as 12-bit pairs: the
//           centre, the span above it, the span below (Nintendo's).
//   the input part, applied to each report in its order
//     REPORT id (FF: any), min length: a report that isn't it isn't the
//            pad's state
//     BUTTONS offset, then what bits 0-7 are: a GP_* bit's number, 24-31 an
//            extra bit (cvpad_info's extra), FF none; | 0x80: pressed when 0
//     HAT    offset, shift, first: (byte >> shift) & 15, minus first, 0-7
//            is up, up-right ... up-left; anything else is centred
//     STICK  axis (0-3: lx ly rx ry) | CVPT_S_SIGNED | _INVERT | _BE,
//            offset, shift << 4 | (bits - 1), centre (u16; s16 when
//            signed), span (u16), dead zone: bits 1-16 from offset (shift
//            up to 7; the bytes little-endian, or big with _BE), read as
//            (value - centre) * GP_STICK_MAX / span (a CAL's centre and
//            spans when it had them), inverted with _INVERT, and 0 when
//            within dead zone * 8 of 0 (the scale is +-GP_STICK_MAX)
//
// A start ends with its last op: the pad is started (RUN), and a report it
// sends then keeps it so (with a quiet limit). Every SEND is followed by its
// WAIT when the pad answers it; one that isn't counts as the step done.
//
// A card file (not read yet): /PLUGINS/PADS.TXT in padtable.txt's lines.
// The menu would turn it into entries (as mkpadtable.py does), put them
// before its own in a table of the same format with CVPT_T_USER set, write
// that to a flash sector of its own outside the partitions (0xFD0000 is
// free: fwlayout.h; written only when the merged CRC differs from what is
// there), and hand that table's place over instead. The first entry that
// fits a pad is the one, so the card's win; need lets a card file use ops
// that a plugin built before them skips, and an op with CVPT_OP_OPTIONAL is
// passed over by a reader that doesn't know it.
//
// Plain C with no Pico dependencies: the firmware and the Mac tests share it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gamepad.h"

#define CVPT_FORMAT    1
#define CVPT_VERSION   1            // this interpreter: entries that need more are skipped
#define CVPT_HDR       20
#define CVPT_MAX_LEN   0x10000u     // a table longer than this isn't believed
#define CVPT_IN_MAX    80           // an entry's input part, at most (copied into the pad's slot)
#define CVPT_NAME_MAX  17           // a name: 16 characters and its 0
#define CVPT_SEND_MAX  64           // a SEND's bytes, at most
#define CVPT_VOUT_MAX  32           // ...on the vendor interface (cvpad.c's buffer)
#define CVPT_REPLY_MAX 80           // a reply on the vendor interface, at most (a Switch 2 flash read: 64 + 16)

enum { CVPT_T_USER = 1 };           // header flags
enum { CVPT_F_LIVE = 1 };           // entry flags

enum {                              // an entry's fields
    CVPT_E_LEN = 0, CVPT_E_NEED = 2, CVPT_E_FLAGS = 3, CVPT_E_VID = 4, CVPT_E_PID = 6, CVPT_E_BCD_LO = 8,
    CVPT_E_BCD_HI = 10, CVPT_E_IN_ITF = 12, CVPT_E_CMD_ITF = 13, CVPT_E_STARTS = 14, CVPT_E_NAME_LEN = 15,
    CVPT_E_REPLY_MS = 16, CVPT_E_QUIET_MS = 18, CVPT_E_IN_LEN = 20, CVPT_E_START_LEN = 22, CVPT_E_NAME = 24,
};

enum {                              // ops
    CVPT_OP_SEND = 0x01, CVPT_OP_WAIT = 0x02, CVPT_OP_DELAY = 0x03, CVPT_OP_CAL = 0x04,
    CVPT_OP_REPORT = 0x10, CVPT_OP_BUTTONS = 0x11, CVPT_OP_HAT = 0x12, CVPT_OP_STICK = 0x13,
};
#define CVPT_OP_OPTIONAL 0x40       // a code with this bit may be passed over by a reader that doesn't know it

enum { CVPT_EP_VOUT, CVPT_EP_HID_OUT, CVPT_EP_FEATURE, CVPT_EP_CTRL };
enum { CVPT_SRC_VIN, CVPT_SRC_HID, CVPT_SRC_CTRL };
enum { CVPT_LAYOUT_NSW12 = 1 };
enum { CVPT_CAL_REQUIRED = 1 };
enum { CVPT_S_SIGNED = 0x04, CVPT_S_INVERT = 0x08, CVPT_S_BE = 0x10 };
#define CVPT_B_NONE   0xFF
#define CVPT_B_EXTRA  24            // BUTTONS: 24-31 are extra's bits 0-7
#define CVPT_B_LOW    0x80          // BUTTONS: pressed when the bit is 0

// a pad's state: where its start is
enum { CVPT_STARTING, CVPT_RUN, CVPT_GAVE_UP };

typedef struct {
    int32_t centre;
    uint16_t below, above;          // the span each side of it
} cvpt_axis_t;

// Sends bytes to ep (CVPT_EP_*). False if it can't now: tried again at the next call.
typedef bool (*cvpt_send_fn)(void *ctx, uint8_t ep, const uint8_t *data, uint16_t len);

typedef struct {
    const uint8_t *e;               // its entry, in the table
    uint16_t pc;                    // the start's op now (from the start's beginning)
    uint8_t state;                  // CVPT_STARTING, _RUN, _GAVE_UP
    uint8_t step;                   // the exchange the start is on: each SEND and its WAIT one
    uint8_t starts;                 // starts since the last report once started (1 while the first runs)
    uint8_t lost;                   // the step whose reply last didn't come; 0xFF none
    uint8_t player;                 // 1-8, for its light (0: none)
    uint8_t extra;                  // the extra bits held now
    uint8_t calibrated;             // bit 0 left, 1 right: given by a CAL
    uint8_t cal_want;               // ...the sticks with a required CAL
    uint8_t in_len;
    uint32_t step_us;               // when the op now began (a WAIT: when its SEND went)
    uint32_t run_us;                // when RUN began, or the last report
    uint32_t init_us, ready_us;     // when this start began; when RUN began (0: not yet)
    uint32_t reports, restarts;     // reports read as its state; starts after the first
    uint32_t sent, replies;         // sends; replies taken
    uint32_t stray, timeouts;       // replies that weren't the step's; replies that never came, sends never sent
    cvpt_axis_t axis[4];            // lx ly rx ry
    gamepad_t pad;
    uint8_t in[CVPT_IN_MAX];        // the entry's input part
} cvpt_t;

// ---- the table -----------------------------------------------------------------------------
// The table at t, checked (magic, format, length, CRC-32): its length, or 0.
uint32_t cvpt_check(const uint8_t *t);

// The table in use: t if it checks out, else none (NULL is none). The menu
// gives its own; cvpad.c gives a plugin the one the launch block points to.
void cvpt_use(const uint8_t *t);
const uint8_t *cvpt_table(void);
bool cvpt_chosen(void);             // cvpt_use() has been called
void cvpt_forget(void);             // ...as if it hadn't (the tests)

static inline uint16_t cvpt_u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t cvpt_u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// The first entry for a pad, of the table in use, that this interpreter
// can run: by VID:PID, bcdDevice, and either the HID interface its reports
// come on (cmd false) or its vendor interface (cmd true). NULL: none.
const uint8_t *cvpt_find(uint16_t vid, uint16_t pid, uint16_t bcd, uint8_t itf, bool cmd);

// an entry's name ("SWITCH 2 PRO"), its vendor interface (FF: none)
static inline const char *cvpt_name(const uint8_t *e) { return (const char *)e + CVPT_E_NAME; }
static inline uint8_t cvpt_cmd_itf(const uint8_t *e) { return e[CVPT_E_CMD_ITF]; }
static inline bool cvpt_live(const uint8_t *e) { return e[CVPT_E_FLAGS] & CVPT_F_LIVE; }

// ---- a pad --------------------------------------------------------------------------------
// a pad of entry e (cvpt_find's) in slot player - 1
void cvpt_init(cvpt_t *p, const uint8_t *e, uint8_t player, uint32_t now_us);

// The start: what's due sent, the clock looked at. Call often (every millisecond).
void cvpt_task(cvpt_t *p, uint32_t now_us, cvpt_send_fn send, void *ctx);

// The start is under way and waits for a reply from src now (CVPT_SRC_*), or -1.
int cvpt_waits(const cvpt_t *p);
static inline bool cvpt_starting(const cvpt_t *p) { return p->state == CVPT_STARTING; }

// What came from src (CVPT_SRC_*): the reply the start waits for moves it on.
void cvpt_reply(cvpt_t *p, uint8_t src, const uint8_t *r, uint16_t len, uint32_t now_us);

// A report from its HID interface, its ID first (when it has IDs). True if
// it was the pad's state and p->pad is up to date.
bool cvpt_report(cvpt_t *p, const uint8_t *r, uint16_t len, uint32_t now_us);

// the start's step for a screen: the exchange it is on, or CVPT_STEP_RUN, CVPT_STEP_GAVE_UP
#define CVPT_STEP_RUN     0xFE
#define CVPT_STEP_GAVE_UP 0xFF
static inline uint8_t cvpt_step(const cvpt_t *p) {
    return p->state == CVPT_RUN ? CVPT_STEP_RUN : p->state == CVPT_GAVE_UP ? CVPT_STEP_GAVE_UP : p->step;
}

// lines about the start (READY, NO REPLY, GAVE UP...), as cvpad_set_log()'s
void cvpt_set_log(void (*fn)(const char *line));
