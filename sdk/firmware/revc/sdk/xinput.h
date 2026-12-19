// xinput.h -- Xbox pads over USB: what they send and what they want sent.
// They aren't HID devices, so hidpad.c never sees them: each kind has a
// vendor interface of its own, and cvpad.c is TinyUSB's driver for it.
//
//   XI_360    Xbox 360 wired pads and pads in XInput mode (Logitech's
//             F310, F510 and F710 with the switch on X): FF/5D/01. They
//             send their state only when it changes.
//   XI_360W   the Xbox 360 Wireless Receiver: FF/5D/81, one interface
//             for each of its 4 pads, which come and go as they're
//             switched on and off (its presence packets).
//   XI_ONE    Xbox One and Series pads: FF/47/D0, interface 0. The pad
//             sends nothing until it's started (GIP's power-on packets).
//   XI_OG     the original Xbox's pads: class 58, subclass 42.
//
// Ported from OGX-Mini's host drivers (tuh_xinput, Xbox360, Xbox360W,
// XboxOne, XboxOG; MIT: Copyright (c) 2024 wiredOpposite, 2024
// OpenStickCommunity, 2021 Jason Skuby, 2020 Ryan Wendland), rewritten in
// plain C without their waits: here nothing blocks. The packets they send
// are what's in OGX-Mini and in Linux's xpad driver; where those differ,
// this follows xpad: the 360 receiver's packets padded to 12 bytes, and
// GIP's sequence number counting up from 0 with each packet.
//
// Plain C with no Pico dependencies: the firmware and the Mac tests share it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gamepad.h"

enum { XI_NONE, XI_360, XI_360W, XI_ONE, XI_OG };

// the start (xinput_next): what's to be sent next
enum {
    XI_STEP_INQUIRY,        // 360W: is a pad there?
    XI_STEP_POWER_ON,       // One: GIP power on
    XI_STEP_S_INIT,         // One: the One S's start packet
    XI_STEP_EXTRA,          // One: the Elite 2's extra input packet (045E:0B00)
    XI_STEP_PDP_LED,        // One: PDP's pads (VID 0E6F) want their light on
    XI_STEP_PDP_AUTH,       // ...and this
    XI_STEP_RUN,            // started: only lights and acks from here
};

#define XI_PACKET_MAX 20    // the longest packet sent (S_INIT, 19 bytes)

typedef struct {
    uint8_t type;           // XI_*
    uint16_t vid, pid;
    bool present;           // a pad is there (the receiver's: since its presence packet)
    uint8_t player;         // 1-4: the 360's ring of lights shows it; 0: not yet
    uint8_t step;           // XI_STEP_*: the start's next packet
    bool led_wanted;        // the player's light, to send
    bool ack_wanted;        // One: an ack for the guide button's packet, to send
    uint8_t ack_seq;
    uint8_t seq;            // One: the next packet's sequence number
    bool guide;             // One: the guide button, which comes in its own packet
    gamepad_t pad;
    uint32_t restarts;      // One: started again (it announced itself again)
} xinput_t;

// What an interface is, from its class, subclass and protocol, its number
// and its alternate setting. XI_NONE: not an Xbox pad's.
int xinput_match(uint8_t cls, uint8_t sub, uint8_t proto, uint8_t itf_num, uint8_t alt);

void xinput_init(xinput_t *x, int type, uint16_t vid, uint16_t pid);

// The player number (1-4) for its light.
void xinput_set_player(xinput_t *x, uint8_t player);

// A packet from the pad's IN endpoint. Returns XI_EV_* bits.
enum { XI_EV_STATE = 1, XI_EV_CONNECT = 2, XI_EV_DISCONNECT = 4, XI_EV_RESTART = 8 };
int xinput_report(xinput_t *x, const uint8_t *r, uint16_t len);

// The next packet to send to the pad, put in out (XI_PACKET_MAX bytes):
// its length, or 0 for none. It isn't taken as sent until xinput_sent(),
// so when the endpoint is busy, ask again later and get the same one.
uint16_t xinput_next(const xinput_t *x, uint8_t *out);
void xinput_sent(xinput_t *x);

// "XBOX 360", "XBOX 360 WIRELESS", "XBOX ONE", "XBOX"
const char *xinput_kind(int type);
