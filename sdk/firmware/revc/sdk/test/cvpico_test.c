// cvpico_test.c -- cvpico.c on the Mac (test/run.sh), against fake drives
// here: an RP2350 bootloader (a FAT16 with INFO_UF2.TXT, that takes UF2
// blocks written anywhere and "restarts" when it has them all), a USB stick
// that must never be read or written, an RP2040 bootloader, and a
// 2E8A:000F drive whose INFO_UF2.TXT doesn't say RP2350. Then: a whole
// UF2 written; refused drives left alone; the cable pulled mid-write; a
// bootloader that restarts before answering the last write; a reader that
// holds back the last block; a block that isn't a UF2 block.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cvpico.h"
#include "cvpico_pvt.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static uint32_t clock_us;
uint32_t time_us_32(void) { return clock_us += 10; }

// ---- the fake drives ------------------------------------------------------------------------
enum { D_PICO, D_STICK, D_RP2040, D_FAKE, ND };
typedef struct {
    bool in;
    uint32_t id;
    uint16_t vid, pid;
    uint32_t blocks;
    const char *info;                   // INFO_UF2.TXT's text (the bootloaders' FAT)
    int reads, writes;
    uint32_t got;                       // UF2 blocks of the main image taken
    uint8_t seen[4096 / 8];
    bool restarted;
} drive_t;
static drive_t dv[ND];
static uint32_t next_id;
static uint32_t main_blocks;            // the main image's numBlocks, as the blocks say
static int lag;                         // passes a transfer takes
static int pull_after = -1;             // the Pico's cable pulled after this many writes
static bool restart_before_answer;      // the last write's answer never comes (it restarted)

typedef struct { int drive; bool write; uint32_t lba; uint8_t *buf; uint16_t count; int left; int result; bool on; } xfer_t;
static xfer_t xf;

static void put16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v, b[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *b, uint32_t v) { put16(b, (uint16_t)v), put16(b + 2, (uint16_t)(v >> 16)); }
static uint32_t get32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

// the bootloader's FAT16: 1 reserved, 2 FATs of 0x81, 512 root entries, 8 sectors a cluster
#define ROOT_LBA (1 + 2 * 0x81)
#define DATA_LBA (ROOT_LBA + 32)
static void fat_sector(int d, uint32_t lba, uint8_t *b) {
    memset(b, 0, 512);
    if (lba == 0) {
        b[0] = 0xEB, b[1] = 0x3C, b[2] = 0x90;
        memcpy(b + 3, "UF2 UF2 ", 8);
        put16(b + 11, 512), b[13] = 8, put16(b + 14, 1), b[16] = 2, put16(b + 17, 512);
        put16(b + 19, 0), b[21] = 0xF8, put16(b + 22, 0x81);
        put32(b + 32, dv[d].blocks);
        b[510] = 0x55, b[511] = 0xAA;
    } else if (lba == ROOT_LBA) {
        memcpy(b, "RP2350     ", 11), b[11] = 0x08;                 // the volume label
        uint8_t *e = b + 32;
        memcpy(e, "INDEX   HTM", 11), e[11] = 0x01, put16(e + 26, 2), put32(e + 28, 120);
        e += 32;
        memcpy(e, "INFO_UF2TXT", 11), e[11] = 0x01, put16(e + 26, 3), put32(e + 28, (uint32_t)strlen(dv[d].info));
    } else if (lba == DATA_LBA + 8) {
        memcpy(b, dv[d].info, strlen(dv[d].info));
    }
}

static void plug(int d, bool in) {
    dv[d].in = in;
    if (in) {
        dv[d].id = ++next_id;
        dv[d].restarted = false;
        dv[d].got = 0;
        memset(dv[d].seen, 0, sizeof dv[d].seen);
    }
    if (!in && xf.on && xf.drive == d) xf.on = false, xf.result = -1;
}

static void take_uf2(int d, const uint8_t *b) {
    if (get32(b) != 0x0A324655u || get32(b + 508) != 0x0AB16F30u) return;
    if (get32(b + 28) != 0xE48BFF59u) return;               // (the E10 block is another "file")
    const uint32_t no = get32(b + 20);
    main_blocks = get32(b + 24);
    if (no < 4096 && !(dv[d].seen[no / 8] & (1u << (no % 8)))) {
        dv[d].seen[no / 8] |= (uint8_t)(1u << (no % 8));
        dv[d].got++;
    }
    if (dv[d].got == main_blocks) dv[d].restarted = true;
}

static void fake_task(void) {
    if (!xf.on) return;
    if (xf.left-- > 0) return;
    const int d = xf.drive;
    xf.on = false;
    if (!dv[d].in) { xf.result = -1; return; }
    if (xf.write) {
        dv[d].writes++;
        for (int i = 0; i < xf.count; i++) take_uf2(d, xf.buf + 512 * i);
        if (pull_after >= 0 && dv[d].writes >= pull_after) { plug(d, false); xf.result = -1; pull_after = -1; return; }
        if (dv[d].restarted) {
            if (restart_before_answer) { xf.result = -1; xf.on = false; return; }
        }
    } else {
        dv[d].reads++;
        for (int i = 0; i < xf.count; i++) fat_sector(d, xf.lba + (uint32_t)i, xf.buf + 512 * i);
    }
    xf.result = 1;
}

static void after_restart(void) {
    for (int d = 0; d < ND; d++)
        if (dv[d].in && dv[d].restarted && !xf.on) plug(d, false);
}

int cvpico_port_list(cvpico_dev_t *devs, int max) {
    int k = 0;
    for (int d = 0; d < ND && k < max; d++)
        if (dv[d].in) devs[k++] = (cvpico_dev_t){dv[d].id, dv[d].vid, dv[d].pid, dv[d].blocks};
    return k;
}
static bool ask(bool write, uint32_t id, uint32_t lba, const uint8_t *buf, uint16_t count) {
    if (xf.on || !count || count > 8) return false;
    for (int d = 0; d < ND; d++) {
        if (!dv[d].in || dv[d].id != id) continue;
        if (lba + count > dv[d].blocks) return false;
        if (write && (dv[d].vid != 0x2E8A || dv[d].pid != 0x000F)) return false;   // as cvusb_pico.c
        xf = (xfer_t){d, write, lba, (uint8_t *)buf, count, lag, 0, true};
        return true;
    }
    return false;
}
bool cvpico_port_read(uint32_t id, uint32_t lba, uint8_t *buf, uint16_t count) { return ask(false, id, lba, buf, count); }
bool cvpico_port_write(uint32_t id, uint32_t lba, const uint8_t *buf, uint16_t count) { return ask(true, id, lba, buf, count); }
int cvpico_port_done(void) { return xf.on ? 0 : xf.result; }

// ---- the UF2: 1 E10 block, then n blocks of the image ----------------------------------------
static uint8_t uf2[700 * 512];
static uint32_t nuf2;
static void make_uf2(uint32_t n) {
    nuf2 = n + 1;
    for (uint32_t i = 0; i < nuf2; i++) {
        uint8_t *b = uf2 + 512 * i;
        memset(b, 0, 512);
        put32(b, 0x0A324655u), put32(b + 4, 0x9E5D5157u), put32(b + 508, 0x0AB16F30u);
        if (i == 0) {
            put32(b + 8, 0xA000), put32(b + 12, 0x10FFFF00u), put32(b + 16, 256), put32(b + 20, 0), put32(b + 24, 2);
            put32(b + 28, 0xE48BFF57u);
        } else {
            put32(b + 8, 0x2000), put32(b + 12, 0x10000000u + 256 * (i - 1)), put32(b + 16, 256);
            put32(b + 20, i - 1), put32(b + 24, n), put32(b + 28, 0xE48BFF59u);
            for (int k = 0; k < 256; k++) b[32 + k] = (uint8_t)(i * 7 + k);
        }
    }
}

static int hold_last;                   // the reader says no to the last block
static int reader_calls;
static bool reader(void *ctx, uint32_t first, uint32_t count, uint8_t *buf) {
    (void)ctx;
    reader_calls++;
    if (first + count > nuf2 || count > CVPICO_BATCH) return false;
    if (hold_last && first + count == nuf2) return false;
    memcpy(buf, uf2 + 512 * first, 512 * count);
    return true;
}

static void run(int passes) {
    for (int i = 0; i < passes; i++) {
        cvpico_poll();
        fake_task();
        after_restart();
        clock_us += 1000;
    }
}

static int wait_not(int state, int passes) {
    for (int i = 0; i < passes && cvpico_state() == state; i++) run(1);
    return cvpico_state();
}

static void setup_drives(void) {
    dv[D_PICO] = (drive_t){.vid = 0x2E8A, .pid = 0x000F, .blocks = 262144,
                                 .info = "UF2 Bootloader v1.0\nModel: Raspberry Pi RP2350\nBoard-ID: RP2350\n"};
    dv[D_STICK] = (drive_t){.vid = 0x0781, .pid = 0x5583, .blocks = 60000000, .info = "RP2350"};
    dv[D_RP2040] = (drive_t){.vid = 0x2E8A, .pid = 0x0003, .blocks = 262144,
                                   .info = "UF2 Bootloader v3.0\nModel: Raspberry Pi RP2\nBoard-ID: RPI-RP2\n"};
    dv[D_FAKE] = (drive_t){.vid = 0x2E8A, .pid = 0x000F, .blocks = 262144,
                                 .info = "UF2 Bootloader v1.0\nModel: Something Else\n"};
}

int main(void) {
    setup_drives();
    make_uf2(600);
    lag = 2;

    // nothing there; a stick: left alone, not even read
    run(10);
    CHECK(cvpico_state() == CVPICO_NONE);
    plug(D_STICK, true);
    run(100);
    CHECK(cvpico_state() == CVPICO_NONE && dv[D_STICK].reads == 0 && dv[D_STICK].writes == 0);
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_NONE && reader_calls == 0);

    // an RP2040's bootloader: left alone
    plug(D_RP2040, true);
    run(20);
    CHECK(cvpico_state() == CVPICO_RP2040 && dv[D_RP2040].reads == 0 && dv[D_RP2040].writes == 0);
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_RP2040);
    plug(D_RP2040, false);
    run(5);
    CHECK(cvpico_state() == CVPICO_NONE);

    // 2E8A:000F that doesn't say RP2350: read, never written
    plug(D_FAKE, true);
    run(100);
    CHECK(cvpico_state() == CVPICO_NOT_RP2350 && dv[D_FAKE].reads >= 2 && dv[D_FAKE].writes == 0);
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_NOT_RP2350 && dv[D_FAKE].writes == 0);
    plug(D_FAKE, false);
    run(5);

    // the real one: checked, written, restarted
    plug(D_PICO, true);
    CHECK(wait_not(CVPICO_NONE, 10) == CVPICO_CHECKING);
    CHECK(wait_not(CVPICO_CHECKING, 100) == CVPICO_READY && dv[D_PICO].writes == 0);
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_WRITING);
    run(50);
    CHECK(cvpico_state() == CVPICO_WRITING && cvpico_written() > 0 && cvpico_written() < nuf2);
    CHECK(wait_not(CVPICO_WRITING, 5000) == CVPICO_DONE);
    CHECK(cvpico_written() == nuf2 && dv[D_PICO].got == 600 && dv[D_PICO].restarted && !dv[D_PICO].in);
    CHECK(dv[D_STICK].reads == 0 && dv[D_STICK].writes == 0);
    run(10);
    CHECK(cvpico_state() == CVPICO_DONE);
    cvpico_again();
    run(10);
    CHECK(cvpico_state() == CVPICO_NONE);

    // the cable pulled halfway: LOST; plugged in again (still a bootloader): ready again
    plug(D_PICO, true);
    CHECK(wait_not(CVPICO_NONE, 10) == CVPICO_CHECKING && wait_not(CVPICO_CHECKING, 100) == CVPICO_READY);
    pull_after = dv[D_PICO].writes + 40;
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_WRITING);
    CHECK(wait_not(CVPICO_WRITING, 5000) == CVPICO_LOST && !dv[D_PICO].restarted);
    CHECK(!strcmp(cvpico_words(CVPICO_LOST), "The Pico was unplugged before the end. Plug it in again to try again."));
    cvpico_again();
    plug(D_PICO, true);
    CHECK(wait_not(CVPICO_NONE, 10) == CVPICO_CHECKING && wait_not(CVPICO_CHECKING, 100) == CVPICO_READY);

    // it restarts before answering the last write: still DONE
    restart_before_answer = true;
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_WRITING);
    CHECK(wait_not(CVPICO_WRITING, 5000) == CVPICO_DONE && dv[D_PICO].restarted);
    restart_before_answer = false;
    cvpico_again();

    // the reader holds back the last block (its SHA-256 didn't match): FAILED, not restarted
    plug(D_PICO, true);
    CHECK(wait_not(CVPICO_NONE, 10) == CVPICO_CHECKING && wait_not(CVPICO_CHECKING, 100) == CVPICO_READY);
    hold_last = 1;
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_WRITING);
    CHECK(wait_not(CVPICO_WRITING, 5000) == CVPICO_FAILED && !dv[D_PICO].restarted && dv[D_PICO].in);
    hold_last = 0;

    // a block that isn't a UF2 block for an RP2350: FAILED before it is sent
    cvpico_again();
    CHECK(wait_not(CVPICO_NONE, 10) == CVPICO_CHECKING && wait_not(CVPICO_CHECKING, 100) == CVPICO_READY);
    const int before = dv[D_PICO].writes;
    put32(uf2 + 512 * 9 + 28, 0xE48BFF56u);                 // an RP2040's family
    CHECK(cvpico_write(nuf2, reader, NULL) == CVPICO_WRITING);
    CHECK(wait_not(CVPICO_WRITING, 5000) == CVPICO_FAILED && dv[D_PICO].writes == before + 2);
    put32(uf2 + 512 * 9 + 28, 0xE48BFF59u);

    // and the stick never saw a thing
    CHECK(dv[D_STICK].reads == 0 && dv[D_STICK].writes == 0);
    printf("cvpico_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
