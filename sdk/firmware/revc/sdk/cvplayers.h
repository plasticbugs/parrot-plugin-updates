// cvplayers.h -- which player each USB pad is, for two-player games. Pad 1
// starts as player 1 and pad 2 as player 2. Select held and R pressed makes a
// pad player 2, Select held and L pressed player 1 again (- is Select on a
// Nintendo pad), and the other pad is the other player. So a lone pad can be
// player 2, beside somebody on the console's controller 1.
//
//   static cvplayers_t players;                 // all zeros: as plugged in
//
//   once a frame:
//   uint8_t pads[2] = {from_console(1), from_console(2)};  // cvf_input(), cvf_input2()
//   for (int n = 0; n < 2; n++) {
//       gamepad_t g;
//       if (!cvusb_pad(n, &g)) continue;        // (or cvpad_get())
//       const int who = cvplayers_pad(&players, n, &g);    // 0 or 1
//       pads[who] |= from_pad(&g);
//   }
//
// cvplayers_pad() takes the L or R that chose out of g->buttons until it's
// let go, so it can have a use of its own in the plugin. Select stays: the
// game sees it. After a pad 2 chose, pad 1 moves over in the next frame.
//
// With cvinput.h (player 1's controls as one): in.pad = players.swap;
// before cvin_update().
//
// Plain C, header-only: the plugin and the Mac tests share it.
#pragma once
#include <stdint.h>

#include "gamepad.h"

typedef struct {
    uint8_t swap;               // 0: pad 1 is player 1; 1: pad 1 is player 2
    uint32_t was[2];            // each pad's L and R, the last time
    uint32_t hide[2];           // those that chose, until they're let go
} cvplayers_t;

// pad n's state (0 or 1) as it was just read; returns its player, 0 or 1
static inline int cvplayers_pad(cvplayers_t *p, int n, gamepad_t *g) {
    const uint32_t lr = g->buttons & (GP_L | GP_R), down = lr & ~p->was[n];
    p->was[n] = lr;
    p->hide[n] &= lr;
    if (g->buttons & GP_MINUS) {
        if (down == GP_L) p->swap = (uint8_t)n;
        if (down == GP_R) p->swap = (uint8_t)!n;
        p->hide[n] |= down;
    }
    g->buttons &= ~p->hide[n];
    return n ^ p->swap;
}
