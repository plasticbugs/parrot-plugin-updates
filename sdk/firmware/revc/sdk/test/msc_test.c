// msc_test.c -- sdk/tinyusb's mass storage host (msc_host.c) and the cart's
// side of it (cvusb_pico.c) on the Mac, against model drives, usbh stood in
// for as far as they meet it (test/run.sh).
//
// Online Updater 0.2.0 on the console found neither the Wi-Fi adapter nor a
// Pico's bootloader through a hub with a card reader behind it. TinyUSB set
// the reader up with TEST UNIT READY (on LUN 0 only), the reader said "not
// ready" for ever, and usbh enumerates one device at a time: every device
// after it waited for good. Here usbh is a model that enumerates one device
// at a time as the real one does, and:
//   - a hub's two-slot card reader, never ready on LUN 0, then a Pico 2 in
//     its bootloader and the Wi-Fi adapter (CDC) after it: the reader is
//     not taken (no endpoint opened, not one request), so the other two are
//     enumerated and the Pico's drive is set up
//   - a USB stick: not taken either, counted as refused
//   - an RP2040's bootloader that needs a few tries: taken, set up
//   - a taken drive that is never ready: given up on after
//     CFG_TUH_MSC_TUR_TRIES, its set-up ended (usbh goes on), not mounted
//   - cvpico_usb_list(): the devices with an address, set up or not, and
//     the counts of drives taken, gone and refused
// With msc_host.c as it was (no tuh_msc_claim_cb, no cap), the Pico and
// the adapter are never enumerated.
#include <stdio.h>
#include <string.h>

#include "tusb_option.h"
#include "host/usbh.h"
#include "host/usbh_pvt.h"
#include "class/msc/msc_host.h"

#include "cvpico.h"
#include "cvpico_pvt.h"

// msc_host.c's driver calls (usbh's class driver table, on the cart)
bool msch_init(void);
uint16_t msch_open(uint8_t rhport, uint8_t dev_addr, const tusb_desc_interface_t *desc_itf, uint16_t max_len);
bool msch_set_config(uint8_t daddr, uint8_t itf_num);
bool msch_xfer_cb(uint8_t dev_addr, uint8_t ep_addr, xfer_result_t event, uint32_t xferred_bytes);
void msch_close(uint8_t dev_addr);
void cvusb_pico_pump(void);

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// ---- the model drives -------------------------------------------------------------------
#define ADDRS (CFG_TUH_DEVICE_MAX + CFG_TUH_HUB)
static struct {
    bool in, mounted;                   // an address; usbh's set-up done (tuh_mounted)
    uint16_t vid, pid;
    uint8_t hub, port;
    bool msc;                           // a drive (else the adapter: CDC)
    uint8_t luns;                       // GET MAX LUN's answer + 1
    int ready_after;                    // TEST UNIT READYs answered "not ready" first (-1: for ever)
    int turs, cmds, opens, ctrls;       // seen
    uint8_t op;                         // the command running
    uint32_t tag;
    bool data_done;
    bool config_done;                   // usbh_driver_set_config_complete()
} d[ADDRS + 1];

static void device(uint8_t a, uint16_t vid, uint16_t pid, bool msc, uint8_t luns, int ready_after) {
    memset(&d[a], 0, sizeof d[a]);
    d[a].vid = vid;
    d[a].pid = pid;
    d[a].hub = CFG_TUH_DEVICE_MAX + 1;
    d[a].port = a;
    d[a].msc = msc;
    d[a].luns = luns;
    d[a].ready_after = ready_after;
}

// ---- usbh, as far as msc_host.c and cvusb_pico.c meet it ----------------------------------
static uint32_t now_us;
uint32_t time_us_32(void) { return now_us; }
uint32_t tusb_time_millis_api(void) { return now_us / 1000; }

static uint8_t enum_buf[CFG_TUH_ENUMERATION_BUFSIZE];
uint8_t *usbh_get_enum_buf(void) { return enum_buf; }

bool tuh_vid_pid_get(uint8_t a, uint16_t *vid, uint16_t *pid) {
    *vid = *pid = 0;
    if (!a || a > ADDRS || !d[a].in) return false;
    *vid = d[a].vid;
    *pid = d[a].pid;
    return true;
}
bool tuh_bus_info_get(uint8_t a, tuh_bus_info_t *b) {
    memset(b, 0, sizeof *b);
    if (a && a <= ADDRS && d[a].in) b->hub_addr = d[a].hub, b->hub_port = d[a].port;
    return true;
}
bool tuh_mounted(uint8_t a) { return a && a <= ADDRS && d[a].in && d[a].mounted; }
bool tuh_connected(uint8_t a) { return a && a <= ADDRS && d[a].in; }
bool tuh_edpt_open(uint8_t a, tusb_desc_endpoint_t const *ep) { (void)ep; d[a].opens++; return true; }
bool usbh_edpt_claim(uint8_t a, uint8_t ep) { (void)a; (void)ep; return true; }
bool usbh_edpt_release(uint8_t a, uint8_t ep) { (void)a; (void)ep; return true; }
bool usbh_edpt_busy(uint8_t a, uint8_t ep) { (void)a; (void)ep; return false; }
bool usbh_edpt_clear_stall(uint8_t a, uint8_t ep) { (void)a; (void)ep; return true; }
bool tuh_task_event_ready(void) { return false; }
bool tuh_task_ext(uint32_t ms, bool in_isr) { (void)ms; (void)in_isr; return false; }
// usbh's enumeration, one device at a time: the next attach waits till the
// one being set up has its drivers' set-up done
static uint8_t attq[8], enumerating;
static int attn;
static void attach(uint8_t a) { attq[attn++] = a; }

void usbh_driver_set_config_complete(uint8_t a, uint8_t itf) {
    (void)itf;
    d[a].config_done = true;
    if (a == enumerating) {             // (the device's only interface: usbh's set-up ends)
        d[a].mounted = true;
        enumerating = 0;
    }
}

// one transfer waiting at a time, as msc_host.c makes them
static struct { bool on, ctrl; uint8_t a, ep; uint8_t *buf; uint16_t len; tuh_xfer_t x; tusb_control_request_t req; } pend;

bool tuh_control_xfer(tuh_xfer_t *x) {
    if (pend.on) return false;
    pend.on = true, pend.ctrl = true;
    pend.x = *x;
    pend.req = *x->setup;
    pend.x.setup = &pend.req;
    return true;
}
bool usbh_edpt_xfer_with_callback(uint8_t a, uint8_t ep, uint8_t *buf, uint16_t len, tuh_xfer_cb_t cb, uintptr_t u) {
    (void)cb; (void)u;
    if (pend.on) return false;
    pend.on = true, pend.ctrl = false;
    pend.a = a, pend.ep = ep, pend.buf = buf, pend.len = len;
    return true;
}

static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v; }

// the drives answer, a transfer at a time, till nothing waits (or a bound)
static void run(void) {
    for (int n = 0; pend.on && n < 10000; n++) {
        pend.on = false;
        now_us += 1000;
        if (pend.ctrl) {                // GET MAX LUN
            d[pend.x.daddr].ctrls++;
            pend.x.buffer[0] = (uint8_t)(d[pend.x.daddr].luns - 1);
            pend.x.result = XFER_RESULT_SUCCESS;
            pend.x.actual_len = 1;
            tuh_xfer_t x = pend.x;
            x.complete_cb(&x);
            continue;
        }
        const uint8_t a = pend.a;
        if (!(pend.ep & 0x80)) {        // a command block (CBW)
            const msc_cbw_t *cbw = (const msc_cbw_t *)pend.buf;
            d[a].op = cbw->command[0];
            d[a].tag = cbw->tag;
            d[a].data_done = cbw->total_bytes == 0;
            d[a].cmds++;
            if (d[a].op == SCSI_CMD_TEST_UNIT_READY) d[a].turs++;
            msch_xfer_cb(a, pend.ep, XFER_RESULT_SUCCESS, pend.len);
            continue;
        }
        if (!d[a].data_done) {          // the data
            memset(pend.buf, 0, pend.len);
            if (d[a].op == SCSI_CMD_READ_CAPACITY_10) {
                put_be32(pend.buf, 262144 - 1);
                put_be32(pend.buf + 4, 512);
            } else if (d[a].op == SCSI_CMD_REQUEST_SENSE) {
                pend.buf[0] = 0x70, pend.buf[2] = 0x02, pend.buf[12] = 0x3A;   // NOT READY, MEDIUM NOT PRESENT
            }
            d[a].data_done = true;
            msch_xfer_cb(a, pend.ep, XFER_RESULT_SUCCESS, pend.len);
            continue;
        }
        msc_csw_t *csw = (msc_csw_t *)pend.buf;   // the status (CSW)
        memset(csw, 0, sizeof *csw);
        csw->signature = MSC_CSW_SIGNATURE;
        csw->tag = d[a].tag;
        bool ok = true;
        if (d[a].op == SCSI_CMD_TEST_UNIT_READY)
            ok = d[a].ready_after >= 0 && d[a].turs > d[a].ready_after;
        csw->status = ok ? MSC_CSW_STATUS_PASSED : MSC_CSW_STATUS_FAILED;
        msch_xfer_cb(a, pend.ep, XFER_RESULT_SUCCESS, sizeof *csw);
    }
}

// what usbh finds on a device: a drive's interface, or the adapter's (CDC ACM)
static const uint8_t msc_itf[] = {
    9, TUSB_DESC_INTERFACE, 0, 0, 2, TUSB_CLASS_MSC, MSC_SUBCLASS_SCSI, MSC_PROTOCOL_BOT, 0,
    7, TUSB_DESC_ENDPOINT, 0x81, TUSB_XFER_BULK, 64, 0, 0,
    7, TUSB_DESC_ENDPOINT, 0x02, TUSB_XFER_BULK, 64, 0, 0,
};
static const uint8_t cdc_itf[] = {
    9, TUSB_DESC_INTERFACE, 0, 0, 1, TUSB_CLASS_CDC, 2, 0, 0,
    7, TUSB_DESC_ENDPOINT, 0x83, TUSB_XFER_INTERRUPT, 8, 0, 16,
};

// usbh: the attaches, in order, each enumerated once the one before is set up.
// A set-up that never ends leaves the rest waiting (the run's transfers are bounded).
static uint16_t opened[ADDRS + 1];
static void usbh_run(void) {
    while (attn && !enumerating) {
        const uint8_t a = attq[0];
        memmove(attq, attq + 1, (size_t)--attn);
        enumerating = a;
        d[a].in = true;
        const uint8_t *itf = d[a].msc ? msc_itf : cdc_itf;
        const uint16_t len = d[a].msc ? sizeof msc_itf : sizeof cdc_itf;
        opened[a] = msch_open(0, a, (const tusb_desc_interface_t *)itf, len);
        if (opened[a]) {
            msch_set_config(a, 0);
            run();
        } else {                        // no driver of these takes it: usbh mounts it without
            d[a].mounted = true;
            enumerating = 0;
        }
    }
}

static int listed(void) {
    cvpico_dev_t l[8];
    return cvpico_port_list(l, 8);
}

int main(void) {
    msch_init();
    cvpico_usbinfo_t info;
    cvpico_usbdev_t u[16];
    cvpico_dev_t l[8];

    // on a hub: a two-slot card reader never ready on LUN 0, then a Pico 2 in
    // its bootloader, then the Wi-Fi adapter
    device(1, 0x0BDA, 0x0306, true, 2, -1);
    device(2, CVPICO_VID, CVPICO_PID_RP2350, true, 1, 0);
    device(3, CVPICO_VID, 0x000A, false, 0, 0);
    attach(1), attach(2), attach(3);
    usbh_run();
    CHECK(opened[1] == 0 && d[1].opens == 0 && d[1].ctrls == 0 && d[1].cmds == 0);   // not a single request
    CHECK(d[1].mounted && !tuh_msc_mounted(1));
    CHECK(opened[2] == sizeof msc_itf && d[2].opens == 2 && d[2].config_done && tuh_msc_mounted(2) && d[2].mounted);
    CHECK(opened[3] == 0 && d[3].mounted);  // the adapter's turn came (its CDC driver takes it on the cart)
    CHECK(!enumerating && !attn);
    CHECK(cvpico_port_list(l, 8) == 1 && l[0].vid == CVPICO_VID && l[0].pid == CVPICO_PID_RP2350 && l[0].blocks == 262144);
    cvpico_usb_list(u, 16, &info);
    CHECK(info.msc_refused == 1 && info.refused_vid == 0x0BDA && info.refused_pid == 0x0306 && info.msc_mounts == 1);

    // a USB stick: left alone
    device(4, 0x0781, 0x5583, true, 1, 0);
    attach(4);
    usbh_run();
    CHECK(opened[4] == 0 && d[4].opens == 0 && d[4].cmds == 0 && d[4].mounted && listed() == 1);

    // an RP2040's bootloader that needs a few tries: still taken
    device(5, CVPICO_VID, CVPICO_PID_RP2040, true, 1, 3);
    attach(5);
    usbh_run();
    CHECK(d[5].turs == 4 && d[5].config_done && tuh_msc_mounted(5) && listed() == 2);

    // a Pico 2 never ready: given up on after CFG_TUH_MSC_TUR_TRIES, its set-up ended so usbh goes on
    device(6, CVPICO_VID, CVPICO_PID_RP2350, true, 1, -1);
    device(7, 0x046D, 0xC31C, false, 0, 0);
    attach(6), attach(7);
    usbh_run();
    CHECK(d[6].turs == CFG_TUH_MSC_TUR_TRIES);
    CHECK(d[6].config_done && d[6].mounted && !tuh_msc_mounted(6) && listed() == 2);
    CHECK(d[7].mounted && !enumerating);

    // the diagnostic list: every device with an address, after 100 ms
    now_us += 200000;
    cvusb_pico_pump();
    const int n = cvpico_usb_list(u, 16, &info);
    CHECK(n == 7);
    CHECK(u[0].daddr == 1 && u[0].vid == 0x0BDA && u[0].pid == 0x0306 && u[0].hub == CFG_TUH_DEVICE_MAX + 1 &&
          u[0].port == 1 && u[0].mounted);
    CHECK(info.msc_refused == 2 && info.refused_vid == 0x0781 && info.msc_mounts == 2 && info.msc_umounts == 0);
    d[6].mounted = false;               // usbh still setting it up: listed, not mounted
    now_us += 200000;
    cvusb_pico_pump();
    CHECK(cvpico_usb_list(u, 16, NULL) == 7 && u[5].daddr == 6 && !u[5].mounted && u[1].mounted);

    // the Pico pulled out: gone from both lists
    msch_close(2);
    d[2].in = false;
    now_us += 200000;
    cvusb_pico_pump();
    CHECK(listed() == 1 && cvpico_usb_list(u, 16, &info) == 6 && info.msc_umounts == 1);

    printf("msc_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
