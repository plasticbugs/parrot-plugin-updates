// cvpico.c -- see cvpico.h. Finds the RP2350's USB bootloader among the
// drives on the hub (cvpico_pvt.h), reads its INFO_UF2.TXT through its
// FAT (the bootloader's drive is a small FAT16 made up on the fly), and
// writes a UF2's blocks to it, a few sectors a transfer, in order. The
// bootloader takes a UF2 block written to any sector; they go to the data
// area, as a computer's copy would put them.
//
// Portable C: the cart builds it with the port in cvusb_pico.c, the kit's
// models with their own port.
#include "cvpico.h"

#include <string.h>

#include "pico/time.h"

#include "cvpico_pvt.h"

#define XFER_MAX_US 10000000u           // one transfer: longer and the Pico has hung

#define UF2_MAGIC0     0x0A324655u
#define UF2_MAGIC1     0x9E5D5157u
#define UF2_MAGIC_END  0x0AB16F30u
#define UF2_FAMILY     0x00002000u      // flags: familyID present

enum {                                  // the check's steps
    K_BOOT,                             // sector 0: a boot sector, or an MBR
    K_VBR,                              // the partition's boot sector (after an MBR)
    K_ROOT,                             // the root directory, a sector at a time
    K_INFO,                             // INFO_UF2.TXT's first sector
};

static struct {
    uint8_t state;
    uint32_t id;                        // the drive: cvpico_dev_t.id
    uint32_t blocks;
    uint8_t step;
    bool xfer;                          // a transfer is running
    uint32_t xfer_at;
    // the FAT
    uint32_t vbr, root_lba, root_secs, root_at, data_lba;
    uint8_t spc;
    // writing
    cvpico_reader_t read;
    void *ctx;
    uint32_t total, done, batch;
    uint32_t end_at;                    // the last batch's transfer failed: when (the Pico may be restarting)
    uint8_t buf[CVPICO_BATCH * 512];
} p;

static uint16_t get16(const uint8_t *b) { return (uint16_t)(b[0] | b[1] << 8); }
static uint32_t get32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

static void set(uint8_t state) {
    p.state = state;
    p.xfer = false;
}

static bool read_sec(uint32_t lba) {
    if (!cvpico_port_read(p.id, lba, p.buf, 1)) return false;
    p.xfer = true;
    p.xfer_at = time_us_32();
    return true;
}

// ---- the check ------------------------------------------------------------------------------
// a FAT12/16 boot sector at lba in p.buf: where its root directory and data are
static bool bpb(uint32_t lba) {
    const uint8_t *b = p.buf;
    if (b[510] != 0x55 || b[511] != 0xAA || (b[0] != 0xEB && b[0] != 0xE9)) return false;
    if (get16(b + 11) != 512 || !b[13] || !b[16]) return false;
    const uint32_t reserved = get16(b + 14), fats = b[16], entries = get16(b + 17), fatsz = get16(b + 22);
    if (!reserved || !entries || !fatsz) return false;   // (FAT32 has neither: not the bootloader's)
    p.spc = b[13];
    p.root_lba = lba + reserved + fats * fatsz;
    p.root_secs = (entries * 32 + 511) / 512;
    p.data_lba = p.root_lba + p.root_secs;
    p.root_at = 0;
    return p.data_lba < p.blocks;
}

static void checked(bool ok) {
    if (!ok) { set(CVPICO_NOT_RP2350); return; }
    switch (p.step) {
    case K_BOOT:
        p.vbr = 0;
        if (bpb(0)) {
            p.step = K_ROOT;
        } else {
            const uint8_t *e = p.buf + 446;             // an MBR's first partition
            if (p.buf[510] != 0x55 || p.buf[511] != 0xAA || !e[4] || !get32(e + 8) || get32(e + 8) >= p.blocks) {
                set(CVPICO_NOT_RP2350);
                return;
            }
            p.step = K_VBR;
            p.vbr = get32(e + 8);
            if (!read_sec(p.vbr)) set(CVPICO_NOT_RP2350);
            return;
        }
        break;
    case K_VBR:
        if (!bpb(p.vbr)) { set(CVPICO_NOT_RP2350); return; }
        p.step = K_ROOT;
        break;
    case K_ROOT:
        for (int i = 0; i < 16; i++) {
            const uint8_t *e = p.buf + 32 * i;
            if (!e[0]) { set(CVPICO_NOT_RP2350); return; }          // the end: no INFO_UF2.TXT
            if (e[0] == 0xE5 || (e[11] & 0x0F) == 0x0F || (e[11] & 0x18)) continue;
            if (memcmp(e, "INFO_UF2TXT", 11)) continue;
            const uint32_t cl = get16(e + 26) | (uint32_t)get16(e + 20) << 16;
            if (cl < 2 || !get32(e + 28)) { set(CVPICO_NOT_RP2350); return; }
            const uint32_t lba = p.data_lba + (cl - 2) * p.spc;
            p.step = K_INFO;
            p.root_secs = get32(e + 28) < 512 ? get32(e + 28) : 512;    // (its length, now)
            if (lba >= p.blocks || !read_sec(lba)) set(CVPICO_NOT_RP2350);
            return;
        }
        if (++p.root_at >= p.root_secs || p.root_at >= 32) { set(CVPICO_NOT_RP2350); return; }
        break;
    case K_INFO: {
        bool says = false;
        for (uint32_t i = 0; i + 6 <= p.root_secs && !says; i++) says = !memcmp(p.buf + i, "RP2350", 6);
        set(says ? CVPICO_READY : CVPICO_NOT_RP2350);
        return;
    }
    }
    if (!read_sec(p.root_lba + p.root_at)) set(CVPICO_NOT_RP2350);
}

// ---- writing --------------------------------------------------------------------------------
static bool uf2_ok(const uint8_t *b) {
    if (get32(b) != UF2_MAGIC0 || get32(b + 4) != UF2_MAGIC1 || get32(b + 508) != UF2_MAGIC_END) return false;
    if (!(get32(b + 8) & UF2_FAMILY) || get32(b + 16) > 476 || get32(b + 20) >= get32(b + 24)) return false;
    const uint32_t fam = get32(b + 28);
    return fam >= 0xE48BFF57u && fam <= 0xE48BFF5Bu && fam != 0xE48BFF58u;  // absolute, the RP2350's three; not data
}

static void write_next(void) {
    if (p.done >= p.total) { set(CVPICO_DONE); return; }
    uint32_t k = p.total - p.done;
    if (k > CVPICO_BATCH) k = CVPICO_BATCH;
    if (!p.read(p.ctx, p.done, k, p.buf)) { set(CVPICO_FAILED); return; }
    for (uint32_t i = 0; i < k; i++)
        if (!uf2_ok(p.buf + 512 * i)) { set(CVPICO_FAILED); return; }
    uint32_t room = p.blocks - p.data_lba;
    uint32_t lba = p.data_lba + p.done % room;
    if (lba + k > p.blocks) lba = p.data_lba;
    if (!cvpico_port_write(p.id, lba, p.buf, (uint16_t)k)) { set(CVPICO_FAILED); return; }
    p.batch = k;
    p.xfer = true;
    p.xfer_at = time_us_32();
}

// ---- the loop -------------------------------------------------------------------------------
void cvpico_poll(void) {
    cvpico_dev_t d[8];
    const int nd = cvpico_port_list(d, 8);
    bool there = false;
    for (int i = 0; i < nd; i++) there |= p.id && d[i].id == p.id;
    if (p.id && !there) {                               // it went
        uint8_t was = p.state;
        // during the last batch: the Pico had it all and restarted (before its answer, maybe)
        if (was == CVPICO_WRITING) was = p.done + p.batch >= p.total ? CVPICO_DONE : CVPICO_LOST;
        if (was == CVPICO_DONE) p.done = p.total;
        p.id = 0;
        p.end_at = 0;
        set(was == CVPICO_DONE || was == CVPICO_FAILED || was == CVPICO_LOST ? was : CVPICO_NONE);
    }
    if (p.end_at) {                                     // still there 3 seconds on: it didn't take it
        if (time_us_32() - p.end_at > 3000000u) {
            p.end_at = 0;
            set(CVPICO_FAILED);
        }
        return;
    }
    if (!p.id && (p.state == CVPICO_NONE)) {
        // a bootloader: only Raspberry Pi's, and of those only the RP2350's is read
        for (int i = 0; i < nd; i++) {
            if (d[i].vid != CVPICO_VID) continue;
            if (d[i].pid == CVPICO_PID_RP2040) {
                p.id = d[i].id;
                set(CVPICO_RP2040);
                break;
            }
            if (d[i].pid != CVPICO_PID_RP2350 || d[i].blocks < 64) continue;
            p.id = d[i].id;
            p.blocks = d[i].blocks;
            p.step = K_BOOT;
            set(CVPICO_CHECKING);
            if (!read_sec(0)) set(CVPICO_NOT_RP2350);
            break;
        }
    }
    if (!p.xfer) return;
    const int r = cvpico_port_done();
    if (!r) {
        if (time_us_32() - p.xfer_at > XFER_MAX_US) {
            set(p.state == CVPICO_WRITING ? CVPICO_FAILED : CVPICO_NOT_RP2350);
        }
        return;
    }
    p.xfer = false;
    if (p.state == CVPICO_CHECKING) {
        checked(r > 0);
    } else if (p.state == CVPICO_WRITING) {
        if (r < 0 && p.done + p.batch >= p.total) {    // the last: the Pico may be restarting
            p.end_at = time_us_32() | 1;
            return;
        }
        if (r < 0) { set(CVPICO_FAILED); return; }
        p.done += p.batch;
        write_next();
    }
}

int cvpico_state(void) { return p.state; }

int cvpico_write(uint32_t nblocks, cvpico_reader_t read, void *ctx) {
    if (p.state != CVPICO_READY) return p.state;
    if (!nblocks || !read) return CVPICO_FAILED;
    p.read = read;
    p.ctx = ctx;
    p.total = nblocks;
    p.done = 0;
    p.batch = 0;
    p.end_at = 0;
    set(CVPICO_WRITING);
    write_next();
    return p.state;
}

uint32_t cvpico_written(void) { return p.done; }

void cvpico_again(void) {
    if (p.xfer && p.state == CVPICO_WRITING) return;
    p.id = 0;
    p.done = p.total = p.batch = 0;
    p.end_at = 0;
    set(CVPICO_NONE);
}

const char *cvpico_words(int state) {
    switch (state) {
    case CVPICO_NONE: return "No Pico in its USB bootloader on the hub.";
    case CVPICO_CHECKING: return "Checking the Pico...";
    case CVPICO_READY: return "A Pico 2 is ready.";
    case CVPICO_NOT_RP2350: return "This drive isn't a Pico 2, so we left it alone.";
    case CVPICO_RP2040: return "This is an older Pico. You need a Pico 2 W.";
    case CVPICO_WRITING: return "Writing to the Pico...";
    case CVPICO_DONE: return "Done. The Pico is restarting.";
    case CVPICO_LOST: return "The Pico was unplugged before the end. Plug it in again to try again.";
    case CVPICO_FAILED: return "Writing to the Pico failed. Unplug it, plug it in and try again.";
    default: return "It didn't work.";
    }
}
