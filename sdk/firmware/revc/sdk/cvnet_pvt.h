// cvnet_pvt.h -- between cvnet.c and the byte pipe to the adapter. On the
// cart that is cvusb_net.c (TinyUSB's CDC host, run in cvusb's timer
// interrupt); on a computer, the kit's models give the same three calls.
// Not for plugins: cvnet.h is theirs.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The adapter's USB serial port: 0 while none is mounted, else a number
// that changes each time one is (a replug is a new adapter).
uint32_t cvnet_port_id(void);

// Up to max bytes that came in, oldest first: how many. waiting: cvnet.c
// is waiting for an answer and has nothing else to do (the models may wait
// a little for it; the cart doesn't).
int cvnet_port_read(uint8_t *buf, int max, bool waiting);

// Room for bytes out now, and bytes out: all of them or none (false).
uint32_t cvnet_port_room(void);
bool cvnet_port_write(const uint8_t *buf, uint32_t n);

#if CVUSB_NET
// cvusb_net.c, from cvusb.c's host task: bytes between TinyUSB and the rings
void cvusb_net_pump(void);
#endif
