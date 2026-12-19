// xinput.c -- see xinput.h.
//
// Ported from OGX-Mini (github.com/wiredopposite/OGX-Mini), whose wired
// code is under this license:
//
//   MIT License
//
//   Copyright (c) 2024 wiredOpposite (wiredopposite.com)
//   Copyright (c) 2024 OpenStickCommunity (gp2040-ce.info)
//   Copyright (c) 2021 Jason Skuby (mytechtoybox.com)
//   Copyright (c) 2020 Ryan Wendland
//
//   Permission is hereby granted, free of charge, to any person obtaining a
//   copy of this software and associated documentation files (the
//   "Software"), to deal in the Software without restriction, including
//   without limitation the rights to use, copy, modify, merge, publish,
//   distribute, sublicense, and/or sell copies of the Software, and to
//   permit persons to whom the Software is furnished to do so, subject to
//   the following conditions:
//
//   The above copyright notice and this permission notice shall be included
//   in all copies or substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
//   OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
//   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
//   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
//   CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
//   TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
//   SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#include "xinput.h"

#include <string.h>

// GIP, the Xbox One's protocol: a packet is command, options, sequence,
// payload length, payload
#define GIP_CMD_ACK         0x01
#define GIP_CMD_ANNOUNCE    0x02
#define GIP_CMD_POWER       0x05
#define GIP_CMD_AUTH        0x06
#define GIP_CMD_VIRTUAL_KEY 0x07
#define GIP_CMD_LED         0x0A
#define GIP_CMD_INPUT       0x20
#define GIP_OPT_ACK         0x10
#define GIP_OPT_INTERNAL    0x20

#define TRIGGER_8   30      // a trigger past this of 255 is a press (XInput's own threshold)
#define TRIGGER_10  120     // ...of 1023 (the One's)

int xinput_match(uint8_t cls, uint8_t sub, uint8_t proto, uint8_t itf_num, uint8_t alt) {
    if (alt != 0) return XI_NONE;
    if (cls == 0xFF && sub == 0x5D && proto == 0x01) return XI_360;
    if (cls == 0xFF && sub == 0x5D && proto == 0x81) return XI_360W;
    // all of a One pad's interfaces carry FF/47/D0 (its audio too): the pad's is the first
    if (cls == 0xFF && sub == 0x47 && proto == 0xD0) return itf_num == 0 ? XI_ONE : XI_NONE;
    if (cls == 0x58 && sub == 0x42) return XI_OG;
    return XI_NONE;
}

// the One's start, the steps this pad takes from s on
static uint8_t one_step(const xinput_t *x, uint8_t s) {
    for (;; s++) {
        if (s == XI_STEP_EXTRA && !(x->vid == 0x045E && x->pid == 0x0B00)) continue;
        if ((s == XI_STEP_PDP_LED || s == XI_STEP_PDP_AUTH) && x->vid != 0x0E6F) continue;
        return s;
    }
}

void xinput_init(xinput_t *x, int type, uint16_t vid, uint16_t pid) {
    memset(x, 0, sizeof *x);
    x->type = (uint8_t)type;
    x->vid = vid;
    x->pid = pid;
    x->present = type != XI_360W;
    x->step = type == XI_360W ? XI_STEP_INQUIRY : type == XI_ONE ? one_step(x, XI_STEP_POWER_ON) : XI_STEP_RUN;
}

void xinput_set_player(xinput_t *x, uint8_t player) {
    x->player = player;
    x->led_wanted = player && (x->type == XI_360 || x->type == XI_360W);
}

static int16_t stick(const uint8_t *p) {
    return (int16_t)((int16_t)(p[0] | p[1] << 8) >> 4);    // -32768..32767 to -2048..2047
}

static void sticks(gamepad_t *g, const uint8_t *p) {
    for (int i = 0; i < 4; i++) g->raw[i] = (uint16_t)(p[2 * i] | p[2 * i + 1] << 8);
    g->lx = stick(p);
    g->ly = stick(p + 2);                   // all of them: y up already
    g->rx = stick(p + 4);
    g->ry = stick(p + 6);
}

// the 360's report (wired, and inside the receiver's): b[0] 00, b[1] its length
static void decode_360(gamepad_t *g, const uint8_t *b) {
    uint32_t k = 0;
    if (b[2] & 0x01) k |= GP_UP;
    if (b[2] & 0x02) k |= GP_DOWN;
    if (b[2] & 0x04) k |= GP_LEFT;
    if (b[2] & 0x08) k |= GP_RIGHT;
    if (b[2] & 0x10) k |= GP_PLUS;          // Start
    if (b[2] & 0x20) k |= GP_MINUS;         // Back
    if (b[2] & 0x40) k |= GP_LSTICK;
    if (b[2] & 0x80) k |= GP_RSTICK;
    if (b[3] & 0x01) k |= GP_L;
    if (b[3] & 0x02) k |= GP_R;
    if (b[3] & 0x04) k |= GP_HOME;          // the guide button
    if (b[3] & 0x10) k |= GP_SOUTH;         // A
    if (b[3] & 0x20) k |= GP_EAST;          // B
    if (b[3] & 0x40) k |= GP_WEST;          // X
    if (b[3] & 0x80) k |= GP_NORTH;         // Y
    if (b[4] > TRIGGER_8) k |= GP_ZL;
    if (b[5] > TRIGGER_8) k |= GP_ZR;
    g->buttons = k;
    sticks(g, b + 6);
}

static void decode_one(xinput_t *x, const uint8_t *r) {
    gamepad_t *g = &x->pad;
    uint32_t k = 0;
    if (r[4] & 0x04) k |= GP_PLUS;          // Menu
    if (r[4] & 0x08) k |= GP_MINUS;         // View
    if (r[4] & 0x10) k |= GP_SOUTH;         // A
    if (r[4] & 0x20) k |= GP_EAST;          // B
    if (r[4] & 0x40) k |= GP_WEST;          // X
    if (r[4] & 0x80) k |= GP_NORTH;         // Y
    if (r[5] & 0x01) k |= GP_UP;
    if (r[5] & 0x02) k |= GP_DOWN;
    if (r[5] & 0x04) k |= GP_LEFT;
    if (r[5] & 0x08) k |= GP_RIGHT;
    if (r[5] & 0x10) k |= GP_L;
    if (r[5] & 0x20) k |= GP_R;
    if (r[5] & 0x40) k |= GP_LSTICK;
    if (r[5] & 0x80) k |= GP_RSTICK;
    if ((r[6] | r[7] << 8) > TRIGGER_10) k |= GP_ZL;
    if ((r[8] | r[9] << 8) > TRIGGER_10) k |= GP_ZR;
    if (x->guide) k |= GP_HOME;
    g->buttons = k;
    sticks(g, r + 10);
}

static void decode_og(gamepad_t *g, const uint8_t *r) {
    uint32_t k = 0;
    if (r[2] & 0x01) k |= GP_UP;
    if (r[2] & 0x02) k |= GP_DOWN;
    if (r[2] & 0x04) k |= GP_LEFT;
    if (r[2] & 0x08) k |= GP_RIGHT;
    if (r[2] & 0x10) k |= GP_PLUS;          // Start
    if (r[2] & 0x20) k |= GP_MINUS;         // Back
    if (r[2] & 0x40) k |= GP_LSTICK;
    if (r[2] & 0x80) k |= GP_RSTICK;
    // the face buttons are pressure sensitive, 0-255: any is a press (as xpad and OGX-Mini read them)
    if (r[4]) k |= GP_SOUTH;                // A
    if (r[5]) k |= GP_EAST;                 // B
    if (r[6]) k |= GP_WEST;                 // X
    if (r[7]) k |= GP_NORTH;                // Y
    if (r[8]) k |= GP_L;                    // black (OGX-Mini's LB)
    if (r[9]) k |= GP_R;                    // white (its RB)
    if (r[10] > TRIGGER_8) k |= GP_ZL;
    if (r[11] > TRIGGER_8) k |= GP_ZR;
    g->buttons = k;
    sticks(g, r + 12);
}

int xinput_report(xinput_t *x, const uint8_t *r, uint16_t len) {
    if (!len) return 0;
    switch (x->type) {
    case XI_360:
        if (len >= 14 && r[0] == 0x00 && r[1] >= 0x14) {
            decode_360(&x->pad, r);
            return XI_EV_STATE;
        }
        return 0;
    case XI_360W: {
        int ev = 0;
        if (len >= 2 && r[0] & 0x08) {      // presence: 08 80 a pad, 08 00 none
            const bool there = r[1] & 0x80;
            if (there != x->present) {
                x->present = there;
                memset(&x->pad, 0, sizeof x->pad);
                if (there) x->led_wanted = x->player != 0;
                ev |= there ? XI_EV_CONNECT : XI_EV_DISCONNECT;
            }
            return ev;
        }
        if (len >= 18 && (r[1] & 0x01) && r[5] == 0x13) {
            if (!x->present) {              // its presence packet missed: the state says it
                x->present = true;
                x->led_wanted = x->player != 0;
                ev |= XI_EV_CONNECT;
            }
            decode_360(&x->pad, r + 4);
            ev |= XI_EV_STATE;
        }
        return ev;
    }
    case XI_ONE:
        if (len < 4) return 0;
        if (r[0] == GIP_CMD_INPUT && len >= 18) {
            decode_one(x, r);
            return XI_EV_STATE;
        }
        if (r[0] == GIP_CMD_VIRTUAL_KEY && len >= 5) {
            if (r[1] == (GIP_OPT_ACK | GIP_OPT_INTERNAL)) {
                x->ack_wanted = true;
                x->ack_seq = r[2];
            }
            x->guide = r[4] & 0x01;
            if (x->guide) x->pad.buttons |= GP_HOME;
            else x->pad.buttons &= ~(uint32_t)GP_HOME;
            return XI_EV_STATE;
        }
        if (r[0] == GIP_CMD_ANNOUNCE) {     // (re)connected: start it again
            x->step = one_step(x, XI_STEP_POWER_ON);
            x->restarts++;
            return XI_EV_RESTART;
        }
        return 0;
    case XI_OG:
        if (len >= 20 && r[0] == 0x00 && r[1] >= 0x14) {
            decode_og(&x->pad, r);
            return XI_EV_STATE;
        }
        return 0;
    }
    return 0;
}

// ---- what's sent ---------------------------------------------------------------------
// the packet xinput_next() gives, and xinput_sent() takes away
enum { OUT_NONE, OUT_ACK, OUT_STEP, OUT_LED };

static int out_kind(const xinput_t *x) {
    if (x->type == XI_ONE && x->ack_wanted) return OUT_ACK;
    if (x->step != XI_STEP_RUN) return OUT_STEP;
    if (x->led_wanted && x->present && x->player) return OUT_LED;
    return OUT_NONE;
}

static uint16_t put(uint8_t *out, const uint8_t *p, uint16_t n) {
    memcpy(out, p, n);
    return n;
}

uint16_t xinput_next(const xinput_t *x, uint8_t *out) {
    // the 360 receiver's: as xpad sends them, 12 bytes
    static const uint8_t inquiry[12] = {0x08, 0x00, 0x0F, 0xC0};
    static const uint8_t power_on[] = {GIP_CMD_POWER, GIP_OPT_INTERNAL, 0, 0x01, 0x00};
    static const uint8_t s_init[] = {GIP_CMD_POWER, GIP_OPT_INTERNAL, 0, 0x0F, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00,
                                     0x00, 0x55, 0x53, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t extra[] = {0x4D, 0x10, 0, 0x02, 0x07, 0x00};
    static const uint8_t pdp_led[] = {GIP_CMD_LED, GIP_OPT_INTERNAL, 0, 0x03, 0x00, 0x01, 0x14};
    static const uint8_t pdp_auth[] = {GIP_CMD_AUTH, GIP_OPT_INTERNAL, 0, 0x02, 0x01, 0x00};
    uint16_t n = 0;
    switch (out_kind(x)) {
    case OUT_NONE: return 0;
    case OUT_ACK: {                         // xpad's ack of the guide button's packet
        static const uint8_t ack[] = {GIP_CMD_ACK, GIP_OPT_INTERNAL, 0, 0x09, 0x00, GIP_CMD_VIRTUAL_KEY,
                                      GIP_OPT_INTERNAL, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
        n = put(out, ack, sizeof ack);
        out[2] = x->ack_seq;
        return n;
    }
    case OUT_LED:
        if (x->type == XI_360) {
            const uint8_t led[] = {0x01, 0x03, (uint8_t)(0x05 + x->player)};   // 6-9: player 1-4's light on
            return put(out, led, sizeof led);
        }
        memset(out, 0, 12);
        out[2] = 0x08;
        out[3] = (uint8_t)(0x40 | (0x05 + x->player));
        return 12;
    case OUT_STEP:
        switch (x->step) {
        case XI_STEP_INQUIRY: return put(out, inquiry, sizeof inquiry);
        case XI_STEP_POWER_ON: n = put(out, power_on, sizeof power_on); break;
        case XI_STEP_S_INIT: n = put(out, s_init, sizeof s_init); break;
        case XI_STEP_EXTRA: n = put(out, extra, sizeof extra); break;
        case XI_STEP_PDP_LED: n = put(out, pdp_led, sizeof pdp_led); break;
        case XI_STEP_PDP_AUTH: n = put(out, pdp_auth, sizeof pdp_auth); break;
        default: return 0;
        }
        out[2] = x->seq;                    // GIP: each packet the next number
        return n;
    }
    return 0;
}

void xinput_sent(xinput_t *x) {
    switch (out_kind(x)) {
    case OUT_ACK: x->ack_wanted = false; break;
    case OUT_LED: x->led_wanted = false; break;
    case OUT_STEP:
        if (x->type == XI_ONE) {
            x->seq++;
            x->step = one_step(x, (uint8_t)(x->step + 1));
        } else {
            x->step = XI_STEP_RUN;
        }
        break;
    }
}

const char *xinput_kind(int type) {
    switch (type) {
    case XI_360: return "XBOX 360";
    case XI_360W: return "XBOX 360 WIRELESS";
    case XI_ONE: return "XBOX ONE";
    case XI_OG: return "XBOX";
    }
    return NULL;
}
