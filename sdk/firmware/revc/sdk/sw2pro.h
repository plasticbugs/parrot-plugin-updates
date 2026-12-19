// sw2pro.h -- the Nintendo Switch 2 Pro Controller over USB (057E:2069).
//
// The pad has two interfaces that matter here:
//
//   0  HID, interrupt IN 81 and OUT 01: its reports, once it is started
//   1  vendor (FF), bulk OUT 02 and IN 82: commands, each with a reply
//
// (2 to 4 are its headset jack's audio, left alone.) Plugged in, the pad
// sends no report until the host starts it on interface 1. The start is
// SDL's (src/joystick/hidapi/SDL_hidapi_switch2.c, zlib license, by Valve
// for SDL), as checked on a pad from a Mac on 2026-12-10:
//
//   flash reads   the sticks' factory calibration (0x13080 left, 0x130C0
//                 right) and the user's (0x1FC040, 0x1FC080: used when
//                 they start B2 A1)
//   commands      07, the feature mask (0C 02), 11, the rumble data (0A),
//                 the features on (0C 04), 01 0C, rumble on (01 01), the
//                 grip buttons (08), report format 09 (03 0A), start
//                 output (03 0D); then the player light (09 07)
//
// A command is 8 bytes and byte 5 more: cmd 91 00 sub 00 n 00 00, then n
// bytes. Its reply starts cmd 01 00 sub (01 or 04: either is a reply), then
// 00 F8 00 00; a flash read's has 64 bytes of data at 0x10 (80 in all). The
// next command goes once the last one's reply is in. A reply that doesn't
// come in SW2PRO_REPLY_US starts the start again from the first command,
// up to SW2PRO_STARTS times; then the pad is given up on until it is
// plugged in again. A started pad that sends no report for SW2PRO_QUIET_US
// is started again too (the same limit: a report clears it).
//
// Report 09 then comes on the HID interface every 4 ms, 64 bytes:
//
//   r[3]   01 B, 02 A, 04 Y, 08 X, 10 R, 20 ZR, 40 +, 80 right stick click
//   r[4]   01 down, 02 right, 04 left, 08 up, 10 L, 20 ZL, 40 -, 80 left click
//   r[5]   01 Home, 02 Capture, 04 GR, 08 GL, 10 C
//   r[6..8], r[9..11]  the left and right sticks, 12 bits x then y, y up
//
// The Joy-Con 2 and the Switch 2's GameCube controller take the same start
// with another report format (07, 08, 0A) and a report of their own: a
// table of formats and decoders here would add them. Not done; nor is
// Bluetooth.
//
// Plain C with no Pico dependencies: the firmware and the Mac tests share it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gamepad.h"
#include "swpro.h"                  // (swpro_axis_t, swpro_axis(): the same stick arithmetic)

#define SW2PRO_VID 0x057E
#define SW2PRO_PID 0x2069

#define SW2PRO_REPLY_US  500000     // a command's reply (the feature mask's takes ~100 ms)
#define SW2PRO_STARTS    3          // starts in a row with no report before it's given up on
#define SW2PRO_QUIET_US  1000000    // started, no report this long: start again
#define SW2PRO_CMD_MAX   28         // the longest command (the rumble data)
#define SW2PRO_REPLY_MAX 80         // the longest reply (a flash read's)
#define SW2PRO_REPORT    0x09       // the report format asked for: the Pro Controller's

// the start, a command a step
enum {
    SW2PRO_CAL_LEFT, SW2PRO_CAL_RIGHT, SW2PRO_USER_LEFT, SW2PRO_USER_RIGHT,
    SW2PRO_INIT_07, SW2PRO_FEATURE_MASK, SW2PRO_INIT_11, SW2PRO_RUMBLE_DATA, SW2PRO_FEATURES_ON,
    SW2PRO_INIT_01_0C, SW2PRO_RUMBLE_ON, SW2PRO_GRIP, SW2PRO_FORMAT, SW2PRO_START_OUTPUT, SW2PRO_LIGHT,
    SW2PRO_RUN,                     // started: its reports come
    SW2PRO_GAVE_UP,                 // SW2PRO_STARTS starts and no report
};
#define SW2PRO_STEPS SW2PRO_RUN

// the buttons gamepad.h has no place for (sw2pro_t.extra)
enum { SW2PRO_X_C = 1, SW2PRO_X_GL = 2, SW2PRO_X_GR = 4 };

// Sends a command on the bulk OUT endpoint. False if it can't now (the
// endpoint is busy): it is tried again at the next call.
typedef bool (*sw2pro_send_fn)(void *ctx, const uint8_t *cmd, uint16_t len);

typedef struct {
    uint8_t step;               // SW2PRO_*
    uint8_t player;             // 1-8: the light shows it (SDL's patterns)
    uint8_t starts;             // starts since the last report once started (1 while the first runs)
    uint8_t lost;               // the step whose reply last didn't come; 0xFF none
    bool waiting;               // the step's command is out
    bool calibrated[2];         // left, right: from the pad (else the defaults)
    uint8_t extra;              // SW2PRO_X_*: held now
    uint32_t step_us, sent_us;  // when the step began; when its command went
    uint32_t run_us;            // when RUN began, or the last report
    uint32_t init_us, ready_us; // when this start began; when RUN began (0: not yet)
    uint32_t reports;           // reports 09 so far
    uint32_t restarts;          // starts after the first
    uint32_t sent, replies;     // commands sent; their replies
    uint32_t stray;             // replies that weren't the step's (a late one, say)
    uint32_t timeouts;          // replies that never came, and commands never sent
    swpro_axis_t axis[4];       // lx, ly, rx, ry
    gamepad_t pad;
    void (*log)(const char *line);  // may be NULL
} sw2pro_t;

bool sw2pro_matches(uint16_t vid, uint16_t pid);

// a new pad: player (1-8) for its light
void sw2pro_init(sw2pro_t *s, uint8_t player, uint32_t now_us);

// Send what's due, and look at the clock. Call often (every millisecond).
void sw2pro_task(sw2pro_t *s, uint32_t now_us, sw2pro_send_fn send, void *ctx);

// The start is under way: a reply may come (a receive should be waiting).
static inline bool sw2pro_starting(const sw2pro_t *s) { return s->step < SW2PRO_RUN; }

// What came on the bulk IN endpoint: the step's reply moves the start on.
void sw2pro_reply(sw2pro_t *s, const uint8_t *r, uint16_t len, uint32_t now_us);

// A report from the HID interface, its id first. True if it was the pad's
// state (report 09) and s->pad is up to date.
bool sw2pro_report(sw2pro_t *s, const uint8_t *r, uint16_t len, uint32_t now_us);

// The command for a step (for the tests): its length, 0 for none.
uint16_t sw2pro_command(const sw2pro_t *s, int step, uint8_t out[SW2PRO_CMD_MAX]);

// What it is doing, for a screen: "CAL LEFT", ..., "READY", "GAVE UP".
const char *sw2pro_step_name(int step);
