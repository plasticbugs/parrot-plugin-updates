// cvusb_pico.c -- the PICO_UF2 feature's USB side (cvpico.h): the drives on
// the hub, through TinyUSB's mass storage host. As for the pads and the
// Wi-Fi adapter, only cvusb.c's timer interrupt touches TinyUSB: the loop
// (cvpico.c) asks for a transfer here, cvusb_pico_pump() starts it from
// the host task, and TinyUSB's callback says how it went.
//
// Writes go only to Raspberry Pi's RP2350 bootloader (2E8A:000F): any
// other drive's write is refused here, whatever cvpico.c asks.
//
// TinyUSB takes only Raspberry Pi's bootloaders (tuh_msc_claim_cb below):
// any other drive is left alone, as with no mass storage host. A hub's
// card reader answered TEST UNIT READY with "not ready" for ever, and
// while TinyUSB set it up it enumerated nothing else: Online Updater 0.2.0
// found neither the Wi-Fi adapter nor the Pico's bootloader on an Anker
// hub with an SD slot (sdk/tinyusb/VENDORED.md).
#include <string.h>

#include "hardware/sync.h"
#include "pico/time.h"
#include "tusb.h"

#include "cvusb.h"
#include "cvpico.h"
#include "cvpico_pvt.h"

#if !CVUSB_PICO_UF2
#error "cvusb_pico.c is PICO_UF2's: cvcart_features() adds it with PICO_UF2"
#endif

#define DEVS 4

static struct {
    uint8_t daddr;                      // 0: a free slot
    uint32_t id;
    uint16_t vid, pid;
    uint32_t blocks;
} dev[DEVS];
static uint32_t mounts;
static uint32_t umounts;                // drives gone (cvpico_usb_list)
static uint32_t refused;                // drives left alone
static uint16_t refused_vid, refused_pid;

// the transfer the loop asked for
static struct {
    volatile uint8_t want;              // 0 none, 1 read, 2 write: waiting to be started
    volatile uint8_t running;
    volatile int8_t done;               // cvpico_port_done()
    uint8_t daddr;
    uint32_t lba;
    uint16_t count;
    uint8_t *buf;
} x;

static int slot_of(uint8_t daddr) {
    for (int i = 0; i < DEVS; i++)
        if (dev[i].daddr == daddr) return i;
    return -1;
}

// TinyUSB's callbacks (the timer's interrupt)
// a drive found: only a Raspberry Pi bootloader's is set up (cvpico.c uses no other)
bool tuh_msc_claim_cb(uint8_t daddr, const tusb_desc_interface_t *itf) {
    (void)itf;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(daddr, &vid, &pid);
    if (vid == CVPICO_VID && (pid == CVPICO_PID_RP2350 || pid == CVPICO_PID_RP2040)) return true;
    refused++;
    refused_vid = vid;
    refused_pid = pid;
    return false;
}

void tuh_msc_mount_cb(uint8_t daddr) {
    const int i = slot_of(0);
    if (i < 0) return;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(daddr, &vid, &pid);
    if (++mounts == 0) mounts = 1;
    dev[i].vid = vid;
    dev[i].pid = pid;
    dev[i].blocks = tuh_msc_get_block_size(daddr, 0) == 512 ? tuh_msc_get_block_count(daddr, 0) : 0;
    dev[i].id = mounts;
    dev[i].daddr = daddr;
}

void tuh_msc_umount_cb(uint8_t daddr) {
    const int i = slot_of(daddr);
    if (i < 0) return;
    umounts++;
    memset(&dev[i], 0, sizeof dev[i]);
    if ((x.want || x.running) && x.daddr == daddr) {
        x.want = 0;
        x.running = 0;
        x.done = -1;
    }
}

static bool xfer_cb(uint8_t daddr, const tuh_msc_complete_data_t *d) {
    (void)daddr;
    x.running = 0;
    x.done = d->csw && d->csw->status == MSC_CSW_STATUS_PASSED ? 1 : -1;
    return true;
}

// what the host has, every 100 ms, for cvpico_usb_list(): every device
// with an address, hubs too
#define SNAP_MAX (CFG_TUH_DEVICE_MAX + CFG_TUH_HUB)
static cvpico_usbdev_t snap[SNAP_MAX];
static int nsnap;
static uint32_t snap_at;

static void snapshot(void) {
    const uint32_t t = time_us_32();
    if (t - snap_at < 100000u) return;
    snap_at = t;
    int k = 0;
    for (uint8_t a = 1; a <= SNAP_MAX; a++) {
        uint16_t vid, pid;
        if (!tuh_vid_pid_get(a, &vid, &pid)) continue;
        tuh_bus_info_t b;
        tuh_bus_info_get(a, &b);
        snap[k].daddr = a;
        snap[k].hub = b.hub_addr;
        snap[k].port = b.hub_port;
        snap[k].mounted = tuh_mounted(a);
        snap[k].vid = vid;
        snap[k].pid = pid;
        k++;
    }
    nsnap = k;
}

void cvusb_pico_pump(void) {
    snapshot();
    if (!x.want) return;
    const int i = slot_of(x.daddr);
    if (x.daddr == 0 || i < 0 || !tuh_msc_mounted(x.daddr)) {
        x.want = 0;
        x.done = -1;
        return;
    }
    if (!tuh_msc_ready(x.daddr)) return;               // (a moment)
    bool ok;
    if (x.want == 2) {
        // the last word on writes: only the RP2350's bootloader
        ok = dev[i].vid == CVPICO_VID && dev[i].pid == CVPICO_PID_RP2350 &&
             tuh_msc_write10(x.daddr, 0, x.buf, x.lba, x.count, xfer_cb, 0);
    } else {
        ok = tuh_msc_read10(x.daddr, 0, x.buf, x.lba, x.count, xfer_cb, 0);
    }
    x.want = 0;
    if (ok) x.running = 1;
    else x.done = -1;
}

// ---- cvpico.c's side (the loop) -------------------------------------------------------
int cvpico_port_list(cvpico_dev_t *devs, int max) {
    int k = 0;
    const uint32_t irq = save_and_disable_interrupts();
    for (int i = 0; i < DEVS && k < max; i++) {
        if (!dev[i].daddr) continue;
        devs[k].id = dev[i].id;
        devs[k].vid = dev[i].vid;
        devs[k].pid = dev[i].pid;
        devs[k].blocks = dev[i].blocks;
        k++;
    }
    restore_interrupts(irq);
    return k;
}

static bool ask(uint8_t kind, uint32_t id, uint32_t lba, uint8_t *buf, uint16_t count) {
    if (!count || count > 8) return false;
    bool ok = false;
    const uint32_t irq = save_and_disable_interrupts();
    int i = -1;
    for (int k = 0; k < DEVS; k++)
        if (dev[k].daddr && dev[k].id == id) i = k;
    if (i >= 0 && !x.want && !x.running && lba + count <= dev[i].blocks &&
        (kind == 1 || (dev[i].vid == CVPICO_VID && dev[i].pid == CVPICO_PID_RP2350))) {
        x.daddr = dev[i].daddr;
        x.lba = lba;
        x.count = count;
        x.buf = buf;
        x.done = 0;
        x.want = kind;
        ok = true;
    }
    restore_interrupts(irq);
    return ok;
}

bool cvpico_port_read(uint32_t id, uint32_t lba, uint8_t *buf, uint16_t count) {
    return ask(1, id, lba, buf, count);
}

bool cvpico_port_write(uint32_t id, uint32_t lba, const uint8_t *buf, uint16_t count) {
    return ask(2, id, lba, (uint8_t *)buf, count);
}

int cvpico_port_done(void) { return x.done; }

int cvpico_usb_list(cvpico_usbdev_t *d, int max, cvpico_usbinfo_t *info) {
    const uint32_t irq = save_and_disable_interrupts();
    int k = 0;
    for (; k < nsnap && k < max; k++) d[k] = snap[k];
    if (info) {
        info->msc_mounts = mounts;
        info->msc_umounts = umounts;
        info->msc_refused = refused;
        info->refused_vid = refused_vid;
        info->refused_pid = refused_pid;
    }
    restore_interrupts(irq);
    return k;
}
