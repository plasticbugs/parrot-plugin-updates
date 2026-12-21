// cvpico_pvt.h -- between cvpico.c and the USB drives on the hub. On the
// cart that is cvusb_pico.c (TinyUSB's mass storage host, run in cvusb's
// timer interrupt); on a computer, the kit's models give the same calls.
// Not for plugins: cvpico.h is theirs.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define CVPICO_VID          0x2E8A      // Raspberry Pi
#define CVPICO_PID_RP2350   0x000F      // the RP2350's USB bootloader
#define CVPICO_PID_RP2040   0x0003      // the RP2040's

typedef struct {
    uint32_t id;                        // changes each time a drive is mounted (never 0)
    uint16_t vid, pid;
    uint32_t blocks;                    // its size in 512-byte sectors
} cvpico_dev_t;

// The drives mounted now, at most max: how many.
int cvpico_port_list(cvpico_dev_t *devs, int max);

// One transfer at a time, of count 512-byte sectors (count <= 8): start
// it (false if it can't: the drive went, or one is running). buf must
// stay as it is until cvpico_port_done() isn't 0. Writes are refused
// (false) to any drive that isn't 2E8A:000F.
bool cvpico_port_read(uint32_t id, uint32_t lba, uint8_t *buf, uint16_t count);
bool cvpico_port_write(uint32_t id, uint32_t lba, const uint8_t *buf, uint16_t count);

// The transfer: 0 still running, 1 done, -1 failed (or its drive went).
int cvpico_port_done(void);

#if CVUSB_PICO_UF2
// cvusb_pico.c, from cvusb.c's host task: starts what the loop asked for
void cvusb_pico_pump(void);
#endif
