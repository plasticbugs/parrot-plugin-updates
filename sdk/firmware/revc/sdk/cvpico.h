// cvpico.h -- putting a UF2 (a firmware) on a Raspberry Pi Pico 2 plugged
// into the cart's USB hub, with no computer: what Online Updater does to
// make a new Pico 2 W into a Parrot Wi-Fi adapter, and to update one.
//
// A Pico 2 in its USB bootloader (new from the shop, plugged in with its
// button held, or sent there by cvnet_bootsel()) is a drive: vendor 0x2E8A,
// product 0x000F, with a file INFO_UF2.TXT that says RP2350. A UF2 is
// written to it as a computer would copy one, its 512-byte blocks one
// after another; when the last is in, the Pico restarts in the new
// firmware.
//
// Safety: this writes to nothing else. A drive must be 2E8A:000F AND its
// INFO_UF2.TXT must say RP2350 before a single sector goes to it; the USB
// side (cvusb_pico.c) refuses writes to any other device too. A USB stick
// or a card reader on the hub isn't even set up: TinyUSB takes only
// Raspberry Pi's bootloaders (2E8A:000F and 2E8A:0003) and leaves any other
// drive alone, as a plugin without PICO_UF2 does.
//
// A plugin turns it on in its CMakeLists.txt:
//
//   cvcart_features(myplugin PICO_UF2 ...)
//
// PICO_UF2 makes the USB port a host (as PADS and NET do) with TinyUSB's
// mass storage host. Plugins that don't ask for it build exactly as
// before.
//
// The loop:
//
//   cvusb_start();
//   for (;;) {
//       cvusb_task();
//       cvpico_poll();                every pass: finds the bootloader, checks
//       ...                           it, and while writing sends the next blocks
//   }
//
// RAM: about 2.5 KB, and TinyUSB's host if the plugin has no other USB host
// feature.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {                                  // cvpico_state()
    CVPICO_NONE = 0,                    // no Pico bootloader on the hub
    CVPICO_CHECKING,                    // a 2E8A:000F drive: reading its INFO_UF2.TXT
    CVPICO_READY,                       // a Pico 2 (RP2350) bootloader: cvpico_write() may go
    CVPICO_NOT_RP2350,                  // 2E8A:000F, but its INFO_UF2.TXT doesn't say RP2350: left alone
    CVPICO_RP2040,                      // an older Pico's bootloader (2E8A:0003): left alone
    CVPICO_WRITING,                     // cvpico_write() is sending the blocks
    CVPICO_DONE,                        // all sent: the Pico restarts in the new firmware
    CVPICO_LOST,                        // the Pico went away before the end
    CVPICO_FAILED,                      // a write failed, or a block wasn't a UF2 block for an RP2350
};

#define CVPICO_BATCH 4                  // blocks a reader is asked for at most

// Call every pass of the loop.
void cvpico_poll(void);

int cvpico_state(void);

// A UF2 for the reader to give, from wherever it is (a file on the card):
// count blocks (count <= CVPICO_BATCH) from block first, 512 bytes each,
// into buf. False stops the writing (CVPICO_FAILED): a reader that checks
// the file's SHA-256 as it goes can hold back the last block (the one that
// makes the Pico restart) when it doesn't match.
typedef bool (*cvpico_reader_t)(void *ctx, uint32_t first, uint32_t count, uint8_t *buf);

// Start writing nblocks blocks (CVPICO_READY only): CVPICO_WRITING, or the
// state that stops it. Each block is checked to be a UF2 block for an
// RP2350 before it is sent.
int cvpico_write(uint32_t nblocks, cvpico_reader_t read, void *ctx);

// Blocks written so far, of the nblocks given (for a progress bar).
uint32_t cvpico_written(void);

// After DONE, LOST or FAILED: forget it and look again (NONE, or READY if
// a bootloader is there).
void cvpico_again(void);

// Plain words for a state, for the screen (under 80 characters).
const char *cvpico_words(int state);

// ---- for a diagnostic page -------------------------------------------------------------
// What the USB host has: every device with an address (hubs too), as seen
// in the last 100 ms. A device with an address that stays unmounted is
// stuck in its set-up, and TinyUSB enumerates nothing else till it ends.
typedef struct {
    uint8_t daddr;                      // its address (hubs from 9)
    uint8_t hub, port;                  // the hub's address and the port it's on (0, 0: the cart's own)
    uint8_t mounted;                    // set up
    uint16_t vid, pid;
} cvpico_usbdev_t;
typedef struct {
    uint32_t msc_mounts;                // drives set up (only Raspberry Pi's bootloaders are)
    uint32_t msc_umounts;               // ...and gone
    uint32_t msc_refused;               // drives left alone (any other: a card reader, a USB stick)
    uint16_t refused_vid, refused_pid;  // the last of them
} cvpico_usbinfo_t;
// The devices (at most max) into d: how many. info (or NULL): the counts.
int cvpico_usb_list(cvpico_usbdev_t *d, int max, cvpico_usbinfo_t *info);

#ifdef __cplusplus
}
#endif
