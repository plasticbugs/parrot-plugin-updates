// cvusb_net.c -- the NET feature's USB side (cvnet.h): the Parrot Wi-Fi
// adapter is a CDC-ACM device (a serial port) on the hub, read and written
// by TinyUSB's CDC host. cvusb.c's host task (the timer's interrupt, every
// millisecond) calls cvusb_net_pump(), which moves bytes between TinyUSB's
// FIFOs and two rings here; cvnet.c, in the loop, takes from and adds to
// the rings with interrupts off for a moment. So, as for the pads, only
// the timer's interrupt touches TinyUSB.
//
// Flow control comes for free: the pump moves only what fits in the ring,
// TinyUSB asks the adapter for more only when its FIFO has room, and the
// adapter reads from the server only as the cart takes the body (its
// window, PROTOCOL.md). Nothing is dropped when the card is slow.
#include <string.h>

#include "hardware/sync.h"
#include "tusb.h"

#include "cvusb.h"
#include "cvnet_pvt.h"

#if !CVUSB_NET
#error "cvusb_net.c is NET's: cvcart_features() adds it with NET"
#endif

#define RX_RING 4096                    // (powers of 2: the counters below wrap cleanly)
#define TX_RING 2048                    // > the largest frame cvnet.c sends (a GET: 1,013 bytes)

static uint8_t rx[RX_RING], tx[TX_RING];
static uint32_t rx_head, rx_tail, tx_head, tx_tail;   // head: the next byte in; tail: the next out
static volatile uint8_t cdc = 0xFF;     // TinyUSB's CDC index of the adapter, 0xFF: none
static volatile uint32_t port_id;       // 0 while none; else changes at each mount
static uint32_t mounts;

// TinyUSB's callbacks (the timer's interrupt). The first CDC device is the
// adapter until it goes; cvnet.c then asks it who it is (HELLO).
void tuh_cdc_mount_cb(uint8_t idx) {
    if (cdc != 0xFF) return;
    rx_head = rx_tail = tx_head = tx_tail = 0;
    cdc = idx;
    if (++mounts == 0) mounts = 1;
    port_id = mounts;
}

void tuh_cdc_umount_cb(uint8_t idx) {
    if (idx != cdc) return;
    cdc = 0xFF;
    port_id = 0;
}

void cvusb_net_pump(void) {
    const uint8_t i = cdc;
    if (i == 0xFF || !tuh_cdc_mounted(i)) return;
    // in: as much as the ring has room for, in at most two pieces
    for (int k = 0; k < 2; k++) {
        const uint32_t used = rx_head - rx_tail;
        uint32_t room = RX_RING - used, at = rx_head % RX_RING;
        if (room > RX_RING - at) room = RX_RING - at;
        if (!room || !tuh_cdc_read_available(i)) break;
        const uint32_t got = tuh_cdc_read(i, rx + at, room);
        if (!got) break;
        rx_head += got;
    }
    // out: as much as TinyUSB's FIFO takes
    bool wrote = false;
    for (int k = 0; k < 2 && tx_head != tx_tail; k++) {
        uint32_t n = tx_head - tx_tail, at = tx_tail % TX_RING;
        if (n > TX_RING - at) n = TX_RING - at;
        const uint32_t put = tuh_cdc_write(i, tx + at, n);
        if (!put) break;
        tx_tail += put;
        wrote = true;
    }
    if (wrote) tuh_cdc_write_flush(i);
}

// ---- cvnet.c's side (the loop) --------------------------------------------------------
uint32_t cvnet_port_id(void) { return port_id; }

int cvnet_port_read(uint8_t *buf, int max, bool waiting) {
    (void)waiting;
    if (max <= 0) return 0;
    const uint32_t irq = save_and_disable_interrupts();
    uint32_t n = rx_head - rx_tail;
    if (n > (uint32_t)max) n = (uint32_t)max;
    for (uint32_t k = 0; k < n;) {             // (two pieces at most)
        const uint32_t at = rx_tail % RX_RING;
        uint32_t m = n - k;
        if (m > RX_RING - at) m = RX_RING - at;
        memcpy(buf + k, rx + at, m);
        rx_tail += m;
        k += m;
    }
    restore_interrupts(irq);
    return (int)n;
}

uint32_t cvnet_port_room(void) {
    if (!port_id) return 0;
    const uint32_t irq = save_and_disable_interrupts();
    const uint32_t room = TX_RING - (tx_head - tx_tail);
    restore_interrupts(irq);
    return room;
}

bool cvnet_port_write(const uint8_t *buf, uint32_t n) {
    const uint32_t irq = save_and_disable_interrupts();
    const bool ok = port_id && TX_RING - (tx_head - tx_tail) >= n;
    for (uint32_t k = 0; ok && k < n;) {
        const uint32_t at = tx_head % TX_RING;
        uint32_t m = n - k;
        if (m > TX_RING - at) m = TX_RING - at;
        memcpy(tx + at, buf + k, m);
        tx_head += m;
        k += m;
    }
    restore_interrupts(irq);
    return ok;
}
