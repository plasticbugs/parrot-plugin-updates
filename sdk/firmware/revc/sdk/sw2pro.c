// sw2pro.c -- see sw2pro.h.
//
// The start's commands, the flash addresses, the calibration's layout and
// the report's are from SDL's src/joystick/hidapi/SDL_hidapi_switch2.c,
// whose notice is this:
//
//   Simple DirectMedia Layer
//   Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>
//
//   This software is provided 'as-is', without any express or implied
//   warranty.  In no event will the authors be held liable for any damages
//   arising from the use of this software.
//
//   Permission is granted to anyone to use this software for any purpose,
//   including commercial applications, and to alter it and redistribute it
//   freely, subject to the following restrictions:
//
//   1. The origin of this software must not be misrepresented; you must not
//      claim that you wrote the original software. If you use this software
//      in a product, an acknowledgment in the product documentation would be
//      appreciated but is not required.
//   2. Altered source versions must be plainly marked as such, and must not be
//      misrepresented as being the original software.
//   3. This notice may not be removed or altered from any source distribution.
//
//   (Its Switch 2 driver: "Code and logic contributed by Valve Corporation
//   under the SDL zlib license.")
//
// This is not SDL's code: it is written again for the cart, in plain C with
// no waits (SDL's waits for each reply with libusb). Altered: one command
// at a time from a task, its reply matched by its first bytes, starts
// again when a reply doesn't come; no serial number, motion or rumble.
#include "sw2pro.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define DEFAULT_CENTRE 2048
#define DEFAULT_SPAN   1536
#define CAL_LEN        9
#define FLASH_DATA     0x10         // a flash read's reply: its data from here
#define FACTORY_AT     0x28         // ...the factory calibration in it
#define USER_AT        2            // ...the user's, after its B2 A1

// the start's commands (SDL's HIDAPI_DriverSwitch2_InitUSB), each 8 bytes and its byte 5 more
static const uint8_t c_07[] = {0x07, 0x91, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
static const uint8_t c_mask[] = {0x0C, 0x91, 0x00, 0x02, 0x00, 0x04, 0x00, 0x00, 0x27, 0x00, 0x00, 0x00};
static const uint8_t c_11[] = {0x11, 0x91, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
static const uint8_t c_rumble[] = {0x0A, 0x91, 0x00, 0x08, 0x00, 0x14, 0x00, 0x00, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                   0xFF, 0xFF, 0xFF, 0x35, 0x00, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const uint8_t c_on[] = {0x0C, 0x91, 0x00, 0x04, 0x00, 0x04, 0x00, 0x00, 0x27, 0x00, 0x00, 0x00};
static const uint8_t c_01_0c[] = {0x01, 0x91, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00};
static const uint8_t c_01_01[] = {0x01, 0x91, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
static const uint8_t c_grip[] = {0x08, 0x91, 0x00, 0x02, 0x00, 0x04, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00};
static const uint8_t c_format[] = {0x03, 0x91, 0x00, 0x0A, 0x00, 0x04, 0x00, 0x00, SW2PRO_REPORT, 0x00, 0x00, 0x00};
static const uint8_t c_start[] = {0x03, 0x91, 0x00, 0x0D, 0x00, 0x08, 0x00, 0x00, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
                                  0xFF, 0xFF};
static const uint8_t *const fixed[] = {c_07, c_mask, c_11, c_rumble, c_on, c_01_0c, c_01_01, c_grip, c_format, c_start};

static const uint8_t c_flash[] = {0x02, 0x91, 0x00, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};  // + address
static const uint32_t flash_addr[4] = {0x13080, 0x130C0, 0x1FC040, 0x1FC080};
static const uint8_t c_light[] = {0x09, 0x91, 0x00, 0x07, 0x00, 0x08, 0x00, 0x00};                          // + 8: the pattern

bool sw2pro_matches(uint16_t vid, uint16_t pid) { return vid == SW2PRO_VID && pid == SW2PRO_PID; }

static void say(sw2pro_t *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(sw2pro_t *s, const char *fmt, ...) {
    if (!s->log) return;
    char line[40];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    s->log(line);
}

const char *sw2pro_step_name(int step) {
    static const char *const name[] = {"CAL LEFT", "CAL RIGHT", "USER LEFT", "USER RIGHT", "CMD 07", "FEATURES",
                                       "CMD 11", "RUMBLE DATA", "FEATURES ON", "CMD 01 0C", "RUMBLE ON", "GRIP",
                                       "FORMAT 09", "START", "LIGHT", "READY", "GAVE UP"};
    return step >= 0 && step <= SW2PRO_GAVE_UP ? name[step] : "?";
}

void sw2pro_init(sw2pro_t *s, uint8_t player, uint32_t now_us) {
    void (*log)(const char *) = s->log;
    memset(s, 0, sizeof *s);
    s->log = log;
    s->player = player;
    s->starts = 1;
    s->lost = 0xFF;
    for (int i = 0; i < 4; i++) {
        s->axis[i].centre = DEFAULT_CENTRE;
        s->axis[i].below = s->axis[i].above = DEFAULT_SPAN;
    }
    s->init_us = s->step_us = s->run_us = now_us;
}

uint16_t sw2pro_command(const sw2pro_t *s, int step, uint8_t out[SW2PRO_CMD_MAX]) {
    if (step >= SW2PRO_CAL_LEFT && step <= SW2PRO_USER_RIGHT) {
        const uint32_t a = flash_addr[step - SW2PRO_CAL_LEFT];
        memcpy(out, c_flash, sizeof c_flash);
        out[12] = (uint8_t)a;
        out[13] = (uint8_t)(a >> 8);
        out[14] = (uint8_t)(a >> 16);
        out[15] = (uint8_t)(a >> 24);
        return 16;
    }
    if (step >= SW2PRO_INIT_07 && step <= SW2PRO_START_OUTPUT) {
        const uint8_t *c = fixed[step - SW2PRO_INIT_07];
        const uint16_t n = (uint16_t)(c[5] + 8);
        memcpy(out, c, n);
        return n;
    }
    if (step == SW2PRO_LIGHT) {
        memset(out, 0, 16);
        memcpy(out, c_light, sizeof c_light);
        out[8] = s->player ? swpro_lights(s->player) : 0;      // (the Switch Pro's: swpro.c)
        return 16;
    }
    return 0;
}

// a start again from the first command, or the pad given up on
static void again(sw2pro_t *s, uint32_t now_us) {
    s->waiting = false;
    s->ready_us = 0;
    if (s->starts >= SW2PRO_STARTS) {
        s->step = SW2PRO_GAVE_UP;
        say(s, "SWITCH 2 GAVE UP");
        return;
    }
    s->starts++;
    s->restarts++;
    s->step = SW2PRO_CAL_LEFT;
    s->init_us = s->step_us = now_us;
}

static void next(sw2pro_t *s, uint32_t now_us) {
    s->waiting = false;
    s->step++;
    s->step_us = now_us;
    if (s->step == SW2PRO_RUN) {
        s->run_us = s->ready_us = now_us;
        say(s, "SWITCH 2 READY");
    }
}

void sw2pro_task(sw2pro_t *s, uint32_t now_us, sw2pro_send_fn send, void *ctx) {
    // (times compared signed: a clock read before a report was stamped is no time passed)
    if (s->step == SW2PRO_GAVE_UP) return;
    if (s->step == SW2PRO_RUN) {
        if ((int32_t)(now_us - s->run_us) > SW2PRO_QUIET_US) {
            say(s, "SW2 NO REPORTS FOR 1 S");
            again(s, now_us);
        }
        return;
    }
    if (s->waiting) {
        if ((int32_t)(now_us - s->sent_us) < SW2PRO_REPLY_US) return;
        s->timeouts++;
        s->lost = s->step;
        say(s, "SW2 NO REPLY: %s", sw2pro_step_name(s->step));
        again(s, now_us);
        return;
    }
    uint8_t c[SW2PRO_CMD_MAX];
    const uint16_t n = sw2pro_command(s, s->step, c);
    if (send(ctx, c, n)) {
        s->waiting = true;
        s->sent_us = now_us;
        s->sent++;
        return;
    }
    if ((int32_t)(now_us - s->step_us) >= SW2PRO_REPLY_US) {     // never got out
        s->timeouts++;
        s->lost = s->step;
        say(s, "SW2 CAN'T SEND: %s", sw2pro_step_name(s->step));
        again(s, now_us);
    }
}

// 9 bytes of a stick's calibration (SDL's ParseStickCalibration): the
// centre, then the span above it, then below, each x then y, 12 bits
static bool parse_cal(sw2pro_t *s, int stick, const uint8_t *d) {
    int v[6];
    for (int i = 0; i < 3; i++) {
        v[2 * i] = d[3 * i] | (d[3 * i + 1] & 0x0F) << 8;
        v[2 * i + 1] = d[3 * i + 1] >> 4 | d[3 * i + 2] << 4;
    }
    for (int i = 0; i < 2; i++)                 // unprogrammed (FF ..) or nonsense: not taken
        if (v[i] < 1000 || v[i] > 3100 || v[2 + i] < 400 || v[2 + i] > 2047 || v[4 + i] < 400 || v[4 + i] > 2047)
            return false;
    for (int i = 0; i < 2; i++) {
        swpro_axis_t *a = &s->axis[2 * stick + i];
        a->centre = (int16_t)v[i];
        a->above = (int16_t)v[2 + i];
        a->below = (int16_t)v[4 + i];
    }
    return true;
}

void sw2pro_reply(sw2pro_t *s, const uint8_t *r, uint16_t len, uint32_t now_us) {
    if (!sw2pro_starting(s) || !s->waiting || len < 8) {
        if (len) s->stray++;
        return;
    }
    uint8_t c[SW2PRO_CMD_MAX];
    sw2pro_command(s, s->step, c);
    const bool flash = s->step <= SW2PRO_USER_RIGHT;
    if (r[0] != c[0] || r[3] != c[3] || (flash && (len < 16 || memcmp(r + 12, c + 12, 4)))) {
        s->stray++;                             // another command's (one that came late)
        return;
    }
    s->replies++;
    if (flash) {
        const int stick = (s->step - SW2PRO_CAL_LEFT) & 1;
        const uint8_t *d = r + FLASH_DATA;
        if (s->step <= SW2PRO_CAL_RIGHT) {
            s->calibrated[stick] = len >= FLASH_DATA + FACTORY_AT + CAL_LEN && parse_cal(s, stick, d + FACTORY_AT);
            if (!s->calibrated[stick]) say(s, "SW2 NO %s CALIBRATION", stick ? "RIGHT" : "LEFT");
        } else if (len >= FLASH_DATA + USER_AT + CAL_LEN && d[0] == 0xB2 && d[1] == 0xA1 &&
                   parse_cal(s, stick, d + USER_AT)) {
            s->calibrated[stick] = true;        // the user's own, from the console's settings
        }
    }
    next(s, now_us);
}

bool sw2pro_report(sw2pro_t *s, const uint8_t *r, uint16_t len, uint32_t now_us) {
    if (len < 12 || r[0] != SW2PRO_REPORT) return false;
    const uint8_t a = r[3], b = r[4], h = r[5];
    uint32_t k = 0;
    if (a & 0x01) k |= GP_SOUTH;        // B
    if (a & 0x02) k |= GP_EAST;         // A
    if (a & 0x04) k |= GP_WEST;         // Y
    if (a & 0x08) k |= GP_NORTH;        // X
    if (a & 0x10) k |= GP_R;
    if (a & 0x20) k |= GP_ZR;
    if (a & 0x40) k |= GP_PLUS;
    if (a & 0x80) k |= GP_RSTICK;
    if (b & 0x01) k |= GP_DOWN;
    if (b & 0x02) k |= GP_RIGHT;
    if (b & 0x04) k |= GP_LEFT;
    if (b & 0x08) k |= GP_UP;
    if (b & 0x10) k |= GP_L;
    if (b & 0x20) k |= GP_ZL;
    if (b & 0x40) k |= GP_MINUS;
    if (b & 0x80) k |= GP_LSTICK;
    if (h & 0x01) k |= GP_HOME;
    if (h & 0x02) k |= GP_CAPTURE;
    s->extra = (uint8_t)((h & 0x10 ? SW2PRO_X_C : 0) | (h & 0x08 ? SW2PRO_X_GL : 0) | (h & 0x04 ? SW2PRO_X_GR : 0));
    gamepad_t *p = &s->pad;
    p->buttons = k;
    for (int i = 0; i < 2; i++) {
        const uint8_t *d = r + 6 + 3 * i;
        p->raw[2 * i] = (uint16_t)(d[0] | (d[1] & 0x0F) << 8);
        p->raw[2 * i + 1] = (uint16_t)(d[1] >> 4 | d[2] << 4);
    }
    p->lx = swpro_axis(&s->axis[0], p->raw[0]);
    p->ly = swpro_axis(&s->axis[1], p->raw[1]);     // (y up already: SDL turns it over for its own axes)
    p->rx = swpro_axis(&s->axis[2], p->raw[2]);
    p->ry = swpro_axis(&s->axis[3], p->raw[3]);
    s->reports++;
    if (s->step == SW2PRO_RUN) {
        s->run_us = now_us;
        s->starts = 0;                          // it works: a later start has its tries again
    }
    return true;
}
