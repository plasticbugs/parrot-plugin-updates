// cvpad -- USB game pads through the cart's USB port, for plugins. The port
// becomes a USB host (TinyUSB), through a powered hub: the cart can't power
// a pad itself. Up to CVPAD_MAX pads at once, each in the slot it took when
// it was plugged in (pad 0 is player 1).
//
//   the Nintendo Switch Pro Controller and pads that act as one (8BitDo's in
//   Switch mode): swpro.c, which starts the pad and reads its full reports
//   the Nintendo Switch 2 Pro Controller (057E:2069), with a cable:
//   sw2pro.c, which starts it on its vendor interface (bulk, through
//   TinyUSB's class driver here, cvpad_xi.h) and reads report 09 from its
//   HID interface. TinyUSB 0.21 (sdk/tinyusb) only. C, GL and GR have no
//   place in gamepad.h: they are cvpad_info()'s extra only. Plugins are
//   built without it (CVPAD_S2 0, cvplugin.cmake): firmware 1.17 and later
//   has the Switch 2 Pro in its pad table, which reads it the same way.
//   The menu, Movies and Pad Test (cvpad_use(... ALL_DRIVERS)) keep it.
//   plain HID pads (D-input: 8BitDo's SN30 Pro, DualShock 4, Logitech's D
//   mode...): hidpad.c, from their report descriptor
//   Xbox pads (XInput: Xbox 360 wired, the Xbox 360 Wireless Receiver's
//   four, Xbox One and Series, the original Xbox's, Logitech's X mode):
//   xinput.c, through TinyUSB's class driver here (cvpad_xi.h). TinyUSB
//   0.21 (sdk/tinyusb) only. A plugin with TinyUSB class drivers of its own
//   defines CVPAD_OWN_APP_DRIVERS and lists CVPAD_DRIVERS (the pad
//   table's, the Switch 2 Pro's and the Xbox pads') with them.
//
// Before all of these: the pad table (cvpadtab.h), the list of pads the
// cart's firmware carries and hands to the plugin it starts (firmware 1.17
// on). A pad the table has is read as it says (CVPAD_TABLE), whatever driver
// here would take it; the drivers here read the rest, and every pad when
// the firmware has no table. TinyUSB 0.21 only; a third class driver here
// takes the vendor interface a table entry names.
//
// Keyboards and mice are let be (SCUMM's usbinput.c is for those).
//
//   cvpad_init()     once: the port becomes a host, and the pads' task
//                    starts: TinyUSB's work and the Switch pads' start, every
//                    millisecond from a timer's interrupt on the calling
//                    core, so a pad is read at its own rate whatever the
//                    plugin's loop is doing. It never waits, with TinyUSB
//                    from sdk/tinyusb (include sdk/cvpad_tinyusb.cmake
//                    before pico_sdk_import.cmake); the pico-sdk's 0.18
//                    sleeps in it for 450 ms and more each time a device is
//                    plugged in, and can panic (sdk/tinyusb/VENDORED.md).
//   cvpad_task()     nothing now (the timer does it); plugins written
//                    before call it each pass of their loop, harmlessly
//   cvpad_get(n, &p) pad n's state: a HID or Xbox pad's at once (at rest
//                    until it sends one), a Switch pad's once it's started.
//                    A button pressed and let go between two calls is
//                    still down in the second: a tap shorter than a frame
//                    isn't lost.
//
// TinyUSB is run from that timer only: a plugin must not call tuh_* from
// its loop (cvpad_set_tick() gives it a turn in the timer's context).
//
// The build: cvpad_use(target) in CMakeLists.txt (cvplugin.cmake). Its
// TinyUSB configuration is sdk/cvpad_tusb/tusb_config.h, or the plugin's
// own with cvpad_use(target OWN_TUSB_CONFIG).
//
// A new plugin uses cvusb.h instead (cvcart_features(target PADS ...)),
// which has the pads and keyboards, mice and MIDI too. There this file is
// built with CVUSB: cvusb owns the port and the timer, so cvpad_init(),
// cvpad_task(), cvpad_stop(), cvpad_drop(), cvpad_set_tick() and
// cvpad_task_max_us() aren't built, and cvusb_pad() is cvpad_get().
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gamepad.h"

#ifdef __cplusplus
extern "C" {
#endif

// The slots: 2, or 1 for a plugin whose game takes one controller
// (cvcart_features(... PADS ONE_PAD) or cvpad_use(... ONE_PAD) sets it)
#ifndef CVPAD_MAX
#define CVPAD_MAX 2
#endif

void cvpad_init(void);
void cvpad_task(void);
// the port let go of again (the task's timer stopped, the host shut down):
// cvpad_init() starts it afresh. The menu does this; a plugin has no need.
void cvpad_stop(void);

// the task's timer stopped and nothing more (no TinyUSB call): for firmware
// that resets the USB controller itself next (the menu, before a plugin)
void cvpad_drop(void);

// pad n's state (false while there's none in slot n, or it's a Switch pad
// that hasn't started yet: that takes a moment). A HID or Xbox pad is at
// rest until its first report: many send one only when something moves.
bool cvpad_get(int n, gamepad_t *p);

// some pad holds all of these buttons (GP_*) now. Unlike cvpad_get() it
// leaves the presses it latches alone: cvk_task() and cvf_task() look with
// it for Select and Start (cvhome.h)
bool cvpad_held(uint32_t buttons);

// pads plugged in now (started or not)
int cvpad_count(void);

// a pad has been in a slot since cvpad_init()
bool cvpad_seen(void);

// the longest a cvpad_task() call has taken so far, in microseconds: what
// a plugin's frame can lose to the pads (for its note to the menu)
uint32_t cvpad_task_max_us(void);

// what's in slot n, for a screen: "SWITCH PRO", "SWITCH 2 PRO", "HID PAD",
// "XBOX 360", "XBOX 360 WIRELESS" (a pad on the receiver), "XBOX ONE",
// "XBOX" (the original's), a table pad's entry name, or NULL
const char *cvpad_kind(int n);

// the directions a pad holds (GP_UP, GP_DOWN, GP_LEFT, GP_RIGHT): its
// d-pad's, or with the d-pad at rest its left stick's past about 40% of
// its way; never both of a pair at once
uint32_t cvpad_dirs(const gamepad_t *p);

// ---- for a test's screen (padtest/plugin) and a plugin's notes ------------------
// CVPAD_TABLE: a pad the table has (cvpadtab.h); its info is laid out as a
// Switch 2 Pro's, with step its exchange (CVPT_STEP_RUN, _GAVE_UP) and
// cvpad_kind() its entry's name
enum { CVPAD_NONE, CVPAD_SWITCH, CVPAD_HID, CVPAD_XINPUT, CVPAD_SWITCH2, CVPAD_TABLE };

typedef struct {
    uint8_t driver;             // CVPAD_*
    uint8_t daddr, idx;         // its device address and HID interface (an Xbox pad: its interface number)
    uint16_t vid, pid;
    uint16_t desc_len;          // its HID report descriptor's length (0: it didn't come)
    uint16_t desc_crc;          // ...its CRC-16 (hidpad_crc), to tell one pad's from another's
    bool builtin;               // read with the descriptor kept for it (hidpad_known_desc)
    bool live;                  // its state can be read (cvpad_get)
    gamepad_t pad;              // the state now (unlatched)
    // reports: all that came; of them: the pad's state, empty ones (a
    // transfer that failed); by_id: Switch 0x30, 0x21, 0x81, others (a HID
    // pad: those read as its state, and those not; an Xbox pad: its state,
    // the receiver's presence packets, others it knows, unknown; a Switch 2
    // Pro: reports 09, its start's replies (bulk), -, other reports)
    uint32_t reports, states, empty, by_id[4];
    uint32_t failed, stalls;    // receives that failed; of them, those the pad stalled
    uint32_t sent, send_busy;   // reports sent to the pad; tries refused (the endpoint busy)
    uint32_t rearm_failed, rearmed; // receives refused; (the count the task has made good)
    uint32_t mount_us, last_us; // when it was mounted; when its last report came
    uint32_t now_us;            // (the clock when this was read: now_us - last_us is the report's age)
    uint32_t gap_max_us;        // the longest between two reports since cvpad_info_lap()
    uint8_t raw[64];            // the last report as it came, its ID first when it has one
    uint8_t raw_len;
    uint8_t extra;              // a Switch 2 Pro's buttons beyond gamepad.h's: SW2PRO_X_* (C, GL, GR)
    // a Switch pad's start (swpro.h): the step it is on (SWPRO_*), the
    // tries so far at it, each step's result, the start's length once done
    // (an Xbox pad: step XI_STEP_*, restarts as xinput_t's; a Switch 2 Pro:
    // step SW2PRO_*, tries its starts since it last worked, result[0] the
    // step whose reply last didn't come (0xFF none), [1] replies that
    // didn't come, [2] replies not the step's, [3] bulk transfers failed;
    // sent its commands)
    uint8_t step, tries, result[8];
    uint32_t restarts, start_us;
    bool calibrated;
    uint8_t xtype, player;      // an Xbox pad: XI_* (xinput.h); the number its light shows (the Switch pads' too)
    bool present;               // ...a pad is there (the receiver's come and go; a Switch 2 Pro: its
                                // vendor interface is configured)
} cvpad_info_t;

// slot n's pad, as it is now; false: none there
bool cvpad_info(int n, cvpad_info_t *out);
void cvpad_info_lap(int n);     // gap_max_us from zero again

// lines about what happens (a pad mounted or unplugged, a HID interface
// that isn't a pad, the Switch start's troubles); fn runs in the timer's
// interrupt: keep it short. NULL: none.
void cvpad_set_log(void (*fn)(const char *line));

// fn runs after each run of the task, in the timer's interrupt: where a
// plugin may call tuh_* itself
void cvpad_set_tick(void (*fn)(void));

#ifdef __cplusplus
}
#endif
