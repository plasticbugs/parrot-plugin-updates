// cvpad.c: see cvpad.h.
#include "cvpad.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "pico/time.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "tusb.h"

#include "cvpadtab.h"
#include "hidpad.h"
#include "sw2pro.h"
#include "swpro.h"
#include "xinput.h"

// Xbox pads (xinput.h) and the Switch 2 Pro's start (sw2pro.h): class
// drivers of cvpad's own, with sdk/tinyusb's TinyUSB, whose drivers' open()
// says how much of the descriptors it takes. A plugin's build has
// CVPAD_S2 0 (cvplugin.cmake): no sw2pro.c, the pad table's entry reads the
// Switch 2 Pro instead (firmware 1.17 and later).
#if defined(CVPAD_S2) && !CVPAD_S2
#define CVPAD_NO_SW2PRO                 // (sw2pro.c isn't in the build)
#endif
#if TUSB_VERSION_NUMBER >= 2100
#define CVPAD_XI 1
#ifndef CVPAD_S2
#define CVPAD_S2 1
#endif
#define CVPAD_PT 1
#include "cvpad_xi.h"
#else
#undef CVPAD_S2
#define CVPAD_XI 0
#define CVPAD_S2 0
#define CVPAD_PT 0
#endif
#ifdef CVPAD_NO_SW2PRO
// only its IDs, to leave the pad to the table
#define sw2pro_matches(vid, pid) ((vid) == SW2PRO_VID && (pid) == SW2PRO_PID)
#endif
#if CVPAD_PT
// the pad table (cvpadtab.h): where the launch block says it is, read in
// place through the XIP window that is neither cached nor translated
#include "hardware/regs/addressmap.h"
#include "cvlaunch.h"
#endif

// A transfer TinyUSB took back (tuh_edpt_abort_xfer): 0.21 says so; 0.18,
// the pico-sdk's (PADTEST18), has no such result
#if TUSB_VERSION_NUMBER >= 2100
#define XFER_ABORTED(r) ((r) == XFER_RESULT_ABORTED)
#else
#define XFER_ABORTED(r) false
#endif

#ifdef CVUSB
// Built into cvusb (cvusb.h, cvcart_features(... PADS)), which owns the
// port, its timer and TinyUSB's HID callbacks: these three are the pads'
// share of the callbacks, which cvusb.c passes every HID interface that
// isn't a keyboard's or a mouse's, and cvpad_poll() is the pads' share of
// the task. cvpad_init() and the rest of the port's life are cvusb's then,
// and aren't built here.
#include "cvusb_pvt.h"
#define tuh_hid_mount_cb           cvpad_hid_mount_cb
#define tuh_hid_umount_cb          cvpad_hid_umount_cb
#define tuh_hid_report_received_cb cvpad_hid_report_received_cb
#define tuh_hid_report_failed_cb   cvpad_hid_report_failed_cb
#endif

#define STICK_DIR 820                   // of GP_STICK_MAX (2047): a direction held past ~40%
#define TICK_US   1000                  // the pads' task runs this often, from a timer
#define HALT_US   100000                // a receive the pad stalled: asked for again this much later

typedef struct {
    uint8_t driver;                     // CVPAD_*; CVPAD_NONE: the slot is free
    uint8_t daddr, idx;                 // the pad's device and HID interface (XInput: its interface number)
    bool live;                          // its state can be read (a HID or Xbox pad: from the start)
    uint32_t latched;                   // buttons seen down since the last cvpad_get()
    uint32_t halt_us;                   // a HID pad's receive stalled then (| 1; 0: none)
    uint8_t xi;                         // an Xbox pad: its entry in xis[]
    union {                             // the driver's (one at a time)
        swpro_t sw;
        hidpad_t hp;
        sw2pro_t s2;                    // (its vendor interface: s2s[], by daddr)
        cvpt_t pt;                      // a pad the table has (its vendor interface: ptvs[], by daddr)
    };
    cvpad_info_t info;                  // (its counters; the rest is filled in when asked)
} slot_t;

static slot_t pads[CVPAD_MAX];

#if CVPAD_XI
// The Xbox pads' interfaces, whether in a slot or not: the receiver's four
// are open while no pad is on them, and a pad past CVPAD_MAX waits here
// for a slot. CVPAD_XI_MAX: 6 (the firmware's), or 5 for a plugin
// (cvplugin.cmake): the receiver's four and one more pad, with one slot or
// two.
#ifndef CVPAD_XI_MAX
#define CVPAD_XI_MAX 6
#endif
#define XI_MAX CVPAD_XI_MAX
typedef struct {
    uint8_t daddr;                      // 0: free
    uint8_t itf_num, ep_in, ep_out;
    uint16_t in_size;
    bool configured;                    // its set_config came: it can be read and written
    bool out_busy;                      // a packet is going out from out[]
    bool rearm;                         // a receive was refused: ask again in the task
    int8_t slot;                        // its pad's slot; -1: none
    uint32_t halt_us;                   // its receive stalled then (| 1; 0: none)
    xinput_t x;
    cvpad_info_t info;                  // its counters
    uint8_t in[64], out[XI_PACKET_MAX];
} xi_t;
static xi_t xis[XI_MAX];
#endif
#if CVPAD_S2
// The Switch 2 Pros' vendor interfaces (bulk OUT and IN: the start's
// commands and replies), one a pad. The pad itself is in its HID
// interface's slot (CVPAD_SWITCH2, sw2pro_t), found by the device address.
#define S2_MAX CVPAD_MAX
typedef struct {
    uint8_t daddr;                      // 0: free
    uint8_t itf_num, ep_out, ep_in;
    bool configured;                    // its set_config came
    bool out_busy, in_busy;             // a command going out; a receive waiting for its reply
    uint8_t errors;                     // transfers that failed (up to 255)
    uint8_t out[SW2PRO_CMD_MAX], in[SW2PRO_REPLY_MAX];
} s2_t;
static s2_t s2s[S2_MAX];
#endif
#if CVPAD_PT
// The vendor interfaces of pads the table has (an entry's commands itf: its
// OUT endpoint, bulk or interrupt, and its IN, for the start's sends and
// replies), one a pad. The pad is in its HID interface's slot (CVPAD_TABLE),
// found by the device address.
typedef struct {
    uint8_t daddr;                      // 0: free
    uint8_t itf_num, ep_out, ep_in;
    bool configured;                    // its set_config came
    bool out_busy, in_busy;             // a send going out; a receive waiting for a reply
    uint8_t errors;                     // transfers that failed (up to 255)
    uint8_t out[CVPT_VOUT_MAX], in[CVPT_REPLY_MAX];
} ptv_t;
static ptv_t ptvs[CVPAD_MAX];
#endif
#ifndef CVUSB
static uint32_t task_max_us;            // the longest run of the task so far
#endif
static bool seen;                       // a pad has been in a slot
static void (*log_fn)(const char *line);
#ifndef CVUSB
static void (*tick_fn)(void);
#if TUSB_VERSION_NUMBER >= 2100
static repeating_timer_t timer;
#endif
static bool timer_on;
#endif

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    if (!log_fn) return;
    char line[48];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    log_fn(line);
}

// the slot of a HID interface's pad (a Switch, Switch 2 or HID one: an Xbox pad's
// interface number can be the same as some HID interface's index)
static bool hid_driver(uint8_t driver) {
    return driver == CVPAD_SWITCH || driver == CVPAD_HID || driver == CVPAD_SWITCH2 || driver == CVPAD_TABLE;
}

#if CVPAD_PT
static bool pt_claims(uint8_t daddr, uint8_t itf_num);
#endif

static slot_t *slot_of(uint8_t daddr, uint8_t idx) {
    for (int n = 0; n < CVPAD_MAX; n++)
        if (hid_driver(pads[n].driver) && pads[n].daddr == daddr && pads[n].idx == idx) return &pads[n];
    return NULL;
}

static slot_t *free_slot(void) {
    for (int n = 0; n < CVPAD_MAX; n++)
        if (pads[n].driver == CVPAD_NONE) return &pads[n];
    return NULL;
}

// the state a slot's pad has now
static const gamepad_t *pad_of(const slot_t *s) {
    switch (s->driver) {
    case CVPAD_SWITCH: return &s->sw.pad;
    case CVPAD_HID: return &s->hp.pad;
    case CVPAD_SWITCH2: return &s->s2.pad;
    case CVPAD_TABLE: return &s->pt.pad;
#if CVPAD_XI
    case CVPAD_XINPUT: return &xis[s->xi].x.pad;
#endif
    }
    return NULL;
}

// a report's share of the counters
static void count_report(cvpad_info_t *i, const uint8_t *r, uint16_t len, uint32_t t) {
    const uint32_t gap = t - i->last_us;
    if (i->reports && gap > i->gap_max_us) i->gap_max_us = gap;
    i->last_us = t;
    i->reports++;
    if (!len) {
        i->empty++;                     // a transfer that failed: nothing to read
        return;
    }
    i->raw_len = (uint8_t)(len < sizeof i->raw ? len : sizeof i->raw);
    memcpy(i->raw, r, i->raw_len);
}

#if CVPAD_PT
static void pt_resolve(void);
// the table's entry for a HID interface, NULL: none (the built-in drivers then)
static const uint8_t *pt_hid_entry(uint8_t daddr, uint8_t idx, uint16_t vid, uint16_t pid) {
    pt_resolve();
    tuh_itf_info_t itf;
    tusb_desc_device_t dev;
    if (!cvpt_table() || !tuh_hid_itf_get_info(daddr, idx, &itf) || !tuh_descriptor_get_device_local(daddr, &dev))
        return NULL;
    return cvpt_find(vid, pid, dev.bcdDevice, itf.desc.bInterfaceNumber, false);
}
#endif

void tuh_hid_mount_cb(uint8_t daddr, uint8_t idx, uint8_t const *desc, uint16_t len) {
    if (slot_of(daddr, idx)) return;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(daddr, &vid, &pid);
    slot_t *s = free_slot();
    if (!s) {                           // both slots taken
        say("HID %u.%u %04X:%04X NO SLOT", daddr, idx, vid, pid);
        return;
    }
    memset(s, 0, sizeof *s);
    const uint32_t t = time_us_32();
    uint16_t klen = 0;
    const uint8_t *known = NULL;
#if CVPAD_PT
    // the table first: the firmware's list is newer than the drivers built in
    const uint8_t *pe = pt_hid_entry(daddr, idx, vid, pid);
    if (pe) {
        cvpt_init(&s->pt, pe, (uint8_t)(s - pads + 1), t);
        s->driver = CVPAD_TABLE;
    } else
#endif
    if (sw2pro_matches(vid, pid)) {
        // the Switch 2 Pro: never the generic HID path, whatever its
        // descriptor says. Its reports come once its vendor interface has
        // started it (the class driver below).
#if CVPAD_S2
        s->s2.log = log_fn;
        sw2pro_init(&s->s2, (uint8_t)(s - pads + 1), t);
        s->driver = CVPAD_SWITCH2;
#else
        say("%04X:%04X SWITCH 2: NO DRIVER", vid, pid);     // (TinyUSB 0.18: no class drivers of ours; a plugin: no table)
        return;
#endif
    } else if (swpro_matches(vid, pid)) {
        s->sw.log = log_fn;
        swpro_init(&s->sw, t);
        s->sw.player = (uint8_t)(s - pads + 1);    // its lights show its slot
        s->driver = CVPAD_SWITCH;
    } else if (hidpad_parse(&s->hp, desc, len, vid)) {
        s->driver = CVPAD_HID;
    } else if ((known = hidpad_known_desc(vid, pid, &klen)) && hidpad_parse(&s->hp, known, klen, vid)) {
        // its own descriptor didn't come, or didn't read as a pad: the one kept for it
        s->driver = CVPAD_HID;
        s->info.builtin = true;
    } else {                            // a keyboard, a mouse, a pad's other interface
        say("%04X:%04X D%u NOT A PAD", vid, pid, len);
        return;
    }
    s->daddr = daddr;
    s->idx = idx;
    s->info.vid = vid;
    s->info.pid = pid;
    s->info.desc_len = len;
    s->info.desc_crc = desc && len ? hidpad_crc(desc, len) : 0;
    s->info.mount_us = s->info.last_us = t;
    // A HID pad is read from the start, at rest until its first report: some
    // send nothing until a button or stick moves (Logitech's F310 in D mode
    // among them, as TinyUSB asks with SET_IDLE 0), and a game would wait
    // for a state ("STARTING") until one was pressed.
    s->live = s->driver == CVPAD_HID || (s->driver == CVPAD_TABLE && cvpt_live(s->pt.e));
    seen = true;
    say("PAD%d %u.%u D%u %s%s", (int)(s - pads) + 1, daddr, idx, len,
        s->driver == CVPAD_SWITCH    ? "SWITCH"
        : s->driver == CVPAD_SWITCH2 ? "SWITCH 2"
        : s->driver == CVPAD_TABLE   ? "TABLE"
                                     : "HID",
        s->info.builtin ? " KEPT DESC" : "");
    if (!tuh_hid_receive_report(daddr, idx)) s->info.rearm_failed++;
}

void tuh_hid_umount_cb(uint8_t daddr, uint8_t idx) {
    slot_t *s = slot_of(daddr, idx);
    if (!s) return;
    say("PAD%d UNPLUGGED", (int)(s - pads) + 1);
    memset(s, 0, sizeof *s);
}

void tuh_hid_report_received_cb(uint8_t daddr, uint8_t idx, uint8_t const *r, uint16_t len) {
    slot_t *s = slot_of(daddr, idx);
    if (s) {
        const uint32_t t = time_us_32();
        cvpad_info_t *i = &s->info;
        count_report(i, r, len, t);
        bool state = false;
        if (len) {
            if (s->driver == CVPAD_SWITCH) {
                i->by_id[r[0] == 0x30 ? 0 : r[0] == 0x21 ? 1 : r[0] == 0x81 ? 2 : 3]++;
                state = swpro_report(&s->sw, r, len, t);
#ifndef CVPAD_NO_SW2PRO
            } else if (s->driver == CVPAD_SWITCH2) {
                state = sw2pro_report(&s->s2, r, len, t);
                i->by_id[state ? 0 : 3]++;
#endif
#if CVPAD_PT
            } else if (s->driver == CVPAD_TABLE) {
                if (cvpt_waits(&s->pt) == CVPT_SRC_HID) cvpt_reply(&s->pt, CVPT_SRC_HID, r, len, t);
                state = cvpt_report(&s->pt, r, len, t);
                i->by_id[state ? 0 : 3]++;
#endif
            } else {
                state = hidpad_report(&s->hp, r, len);
                i->by_id[state ? 0 : 3]++;
            }
        }
        if (state) {
            s->live = true;
            i->states++;
            s->latched |= pad_of(s)->buttons;
        }
    }
    // the next one: asked for here on every path, or the pad goes quiet
    // (task() asks again if this is refused)
    if (!tuh_hid_receive_report(daddr, idx) && s) s->info.rearm_failed++;
}

// A receive that failed (TinyUSB 0.21 says so here, not as an empty
// report). Asked for again as TinyUSB's own default does, but counted; and
// after a stall too, a little later (the default gives up on the pad then).
void tuh_hid_report_failed_cb(uint8_t daddr, uint8_t idx, xfer_result_t result) {
    slot_t *s = slot_of(daddr, idx);
    if (s) {
        s->info.failed++;
        if (result == XFER_RESULT_STALLED) {
            s->info.stalls++;
            s->halt_us = time_us_32() | 1;
            return;
        }
    }
    if (result != XFER_RESULT_STALLED && !XFER_ABORTED(result) && !tuh_hid_receive_report(daddr, idx) && s)
        s->info.rearm_failed++;
}

static bool send(void *ctx, uint8_t id, const uint8_t *data, uint16_t len) {
    slot_t *s = ctx;
    if (tuh_hid_send_ready(s->daddr, s->idx) && tuh_hid_send_report(s->daddr, s->idx, id, data, len)) {
        s->info.sent++;
        return true;
    }
    s->info.send_busy++;
    return false;
}

#if CVPAD_XI
static void xi_task(uint32_t t);
#endif
#if CVPAD_S2
static void s2_task(slot_t *s, uint32_t t);
#endif
#if CVPAD_PT
static void pt_task(slot_t *s, uint32_t t);
#endif

// The pads' share of the task: the Switch pads' start, the Xbox pads'
// packets, and receives that were refused (or stalled), asked for again.
static inline __attribute__((always_inline)) void pads_task(uint32_t t) {
    for (int n = 0; n < CVPAD_MAX; n++) {
        slot_t *s = &pads[n];
        if (s->driver == CVPAD_SWITCH) swpro_task(&s->sw, t, send, s);
#if CVPAD_S2
        if (s->driver == CVPAD_SWITCH2) s2_task(s, t);
#endif
#if CVPAD_PT
        if (s->driver == CVPAD_TABLE) pt_task(s, t);
#endif
        if (!hid_driver(s->driver)) continue;
        if (s->halt_us) {               // stalled: again once HALT_US has passed
            if ((int32_t)(t - s->halt_us) < (int32_t)HALT_US) continue;
            s->halt_us = 0;
            if (!tuh_hid_receive_report(s->daddr, s->idx)) s->info.rearm_failed++;
        }
        // a receive that was refused (the endpoint still claimed): again
        if (s->info.rearm_failed != s->info.rearmed && tuh_hid_receive_report(s->daddr, s->idx))
            s->info.rearmed = s->info.rearm_failed;
    }
#if CVPAD_XI
    xi_task(t);
#endif
}

#if CVPAD_XI
// ---- Xbox pads: TinyUSB's class driver for them (cvpad_xi.h) ---------------------------
// After OGX-Mini's tuh_xinput.cpp (MIT; xinput.c has its notice), with no
// waits: a packet to send goes from the task, when the OUT endpoint is free.
static xi_t *xi_of_itf(uint8_t daddr, uint8_t itf_num) {
    for (int i = 0; i < XI_MAX; i++)
        if (xis[i].daddr == daddr && xis[i].itf_num == itf_num) return &xis[i];
    return NULL;
}

static xi_t *xi_of_ep(uint8_t daddr, uint8_t ep) {
    for (int i = 0; i < XI_MAX; i++)
        if (xis[i].daddr == daddr && (xis[i].ep_in == ep || (xis[i].ep_out && xis[i].ep_out == ep))) return &xis[i];
    return NULL;
}

// its pad into a free slot, its light the slot's number
static void xi_take_slot(xi_t *e, uint32_t t) {
    if (e->slot >= 0) return;
    slot_t *s = free_slot();
    if (!s) {
        say("XBOX %u.%u NO SLOT", e->daddr, e->itf_num);
        return;
    }
    memset(s, 0, sizeof *s);
    s->driver = CVPAD_XINPUT;
    s->daddr = e->daddr;
    s->idx = e->itf_num;
    s->xi = (uint8_t)(e - xis);
    // read from the start, at rest: a 360 pad sends its state only when it changes
    s->live = true;
    e->slot = (int8_t)(s - pads);
    e->info.mount_us = t;
    xinput_set_player(&e->x, (uint8_t)(e->slot + 1));
    seen = true;
    say("PAD%d %u.%u %s", e->slot + 1, e->daddr, e->itf_num, xinput_kind(e->x.type));
}

static void xi_drop_slot(xi_t *e) {
    if (e->slot < 0) return;
    say("PAD%d UNPLUGGED", e->slot + 1);
    memset(&pads[e->slot], 0, sizeof pads[0]);
    e->slot = -1;
    xinput_set_player(&e->x, 0);
}

static bool xi_arm(xi_t *e) {
    if (!usbh_edpt_claim(e->daddr, e->ep_in)) return false;
    if (!usbh_edpt_xfer(e->daddr, e->ep_in, e->in, e->in_size)) {
        usbh_edpt_release(e->daddr, e->ep_in);
        return false;
    }
    return true;
}

static void xi_rearm(xi_t *e) {
    if (!xi_arm(e)) {
        e->rearm = true;
        e->info.rearm_failed++;
    }
}

bool cvpad_xi_init(void) {
    memset(xis, 0, sizeof xis);
    return true;
}

bool cvpad_xi_deinit(void) {
    memset(xis, 0, sizeof xis);
    return true;
}

// An interface TinyUSB found: an Xbox pad's (xinput_match) is taken, with
// its interrupt endpoints, through the descriptors before the next
// interface's.
uint16_t cvpad_xi_open(uint8_t rhport, uint8_t daddr, tusb_desc_interface_t const *itf, uint16_t max_len) {
    (void)rhport;
    const int type = xinput_match(itf->bInterfaceClass, itf->bInterfaceSubClass, itf->bInterfaceProtocol,
                                  itf->bInterfaceNumber, itf->bAlternateSetting);
    if (type == XI_NONE || max_len < sizeof *itf || pt_claims(daddr, itf->bInterfaceNumber)) return 0;
    xi_t *e = NULL;
    for (int i = 0; i < XI_MAX && !e; i++)
        if (!xis[i].daddr) e = &xis[i];
    if (!e) {
        say("XBOX %u.%u NO ROOM", daddr, itf->bInterfaceNumber);
        return 0;
    }
    const uint8_t *p0 = (const uint8_t *)itf, *end = p0 + max_len, *p = tu_desc_next(p0);
    uint8_t ep_in = 0, ep_out = 0;
    uint16_t in_size = 0;
    for (; p + 2 <= end && tu_desc_len(p) >= 2 && p + tu_desc_len(p) <= end; p = tu_desc_next(p)) {
        const uint8_t type_d = tu_desc_type(p);
        if (type_d == TUSB_DESC_INTERFACE || type_d == TUSB_DESC_INTERFACE_ASSOCIATION) break;
        if (type_d != TUSB_DESC_ENDPOINT || tu_desc_len(p) < sizeof(tusb_desc_endpoint_t)) continue;
        const tusb_desc_endpoint_t *ep = (const tusb_desc_endpoint_t *)p;
        if (ep->bmAttributes.xfer != TUSB_XFER_INTERRUPT) continue;
        const bool in = tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN;
        if (in ? ep_in : ep_out) continue;
        if (in && tu_edpt_packet_size(ep) > sizeof e->in) continue;
        if (!tuh_edpt_open(daddr, ep)) continue;
        if (in) {
            ep_in = ep->bEndpointAddress;
            in_size = tu_edpt_packet_size(ep);
        } else {
            ep_out = ep->bEndpointAddress;
        }
    }
    if (!ep_in) return 0;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(daddr, &vid, &pid);
    memset(e, 0, sizeof *e);
    e->daddr = daddr;
    e->itf_num = itf->bInterfaceNumber;
    e->ep_in = ep_in;
    e->ep_out = ep_out;
    e->in_size = in_size;
    e->slot = -1;
    e->info.vid = vid;
    e->info.pid = pid;
    xinput_init(&e->x, type, vid, pid);
    return (uint16_t)(p - p0);
}

// The device is configured: a wired pad takes a slot, the receiver asks
// what's on it, and each starts reading (the packets go out from the task).
bool cvpad_xi_set_config(uint8_t daddr, uint8_t itf_num) {
    xi_t *e = xi_of_itf(daddr, itf_num);
    if (e) {
        const uint32_t t = time_us_32();
        e->configured = true;
        e->info.last_us = t;
        static const char *const short_kind[] = {"", "X360", "X360W", "XONE", "XOG"};
        say("XI %u.%u %04X:%04X %s", daddr, itf_num, e->info.vid, e->info.pid, short_kind[e->x.type]);
        if (e->x.present) xi_take_slot(e, t);
        xi_rearm(e);
    }
    usbh_driver_set_config_complete(daddr, itf_num);    // (every path: TinyUSB waits for it)
    return true;
}

bool cvpad_xi_xfer_cb(uint8_t daddr, uint8_t ep, xfer_result_t result, uint32_t n) {
    xi_t *e = xi_of_ep(daddr, ep);
    if (!e) return false;
    if (ep == e->ep_out) {
        e->out_busy = false;            // sent, or dropped: the start goes on regardless
        return true;
    }
    if (result != XFER_RESULT_SUCCESS) {
        e->info.failed++;
        if (result == XFER_RESULT_STALLED) {
            e->info.stalls++;
            e->halt_us = time_us_32() | 1;
        } else if (result != XFER_RESULT_ABORTED) {
            xi_rearm(e);
        }
        return true;
    }
    const uint32_t t = time_us_32();
    const uint16_t len = (uint16_t)(n < sizeof e->in ? n : sizeof e->in);
    count_report(&e->info, e->in, len, t);
    const int ev = xinput_report(&e->x, e->in, len);
    e->info.by_id[ev & XI_EV_STATE ? 0 : ev & (XI_EV_CONNECT | XI_EV_DISCONNECT) ? 1 : ev ? 2 : 3]++;
    if (ev & XI_EV_DISCONNECT) xi_drop_slot(e);
    if (ev & XI_EV_CONNECT) xi_take_slot(e, t);
    if (ev & XI_EV_RESTART) say("XBOX %u.%u STARTS AGAIN", daddr, e->itf_num);
    if ((ev & XI_EV_STATE) && e->slot >= 0) {
        e->info.states++;
        pads[e->slot].latched |= e->x.pad.buttons;
    }
    xi_rearm(e);
    return true;
}

void cvpad_xi_close(uint8_t daddr) {
    for (int i = 0; i < XI_MAX; i++) {
        if (xis[i].daddr != daddr) continue;
        xi_drop_slot(&xis[i]);
        memset(&xis[i], 0, sizeof xis[i]);
    }
}

// the task's share: packets to the pads (their start, lights, acks), a pad
// waiting for a slot that's free now, receives asked for again
static void xi_task(uint32_t t) {
    for (int i = 0; i < XI_MAX; i++) {
        xi_t *e = &xis[i];
        if (!e->daddr || !e->configured) continue;
        if (e->x.present && e->slot < 0 && free_slot()) xi_take_slot(e, t);
        if (e->halt_us && (int32_t)(t - e->halt_us) >= (int32_t)HALT_US) {
            e->halt_us = 0;
            xi_rearm(e);
        }
        if (e->rearm) {
            e->rearm = false;
            if (xi_arm(e)) e->info.rearmed++;
            else e->rearm = true;
        }
        if (!e->ep_out || e->out_busy) continue;
        const uint16_t len = xinput_next(&e->x, e->out);
        if (!len) continue;
        if (usbh_edpt_claim(e->daddr, e->ep_out)) {
            if (usbh_edpt_xfer(e->daddr, e->ep_out, e->out, len)) {
                e->out_busy = true;
                e->info.sent++;
                xinput_sent(&e->x);
                continue;
            }
            usbh_edpt_release(e->daddr, e->ep_out);
        }
        e->info.send_busy++;
    }
}

#endif

#if CVPAD_S2
// ---- the Switch 2 Pro's vendor interface: TinyUSB's class driver for it (cvpad_xi.h) -----
// Interface 1 (class FF, bulk OUT and IN) of a 057E:2069 is taken with its
// two endpoints. The start (sw2pro.c) runs from the task once the interface
// is configured and the pad's HID interface (0, configured before it) has a
// slot: a command out at a time, a receive waiting for its reply.
static s2_t *s2_of(uint8_t daddr) {
    for (int i = 0; i < S2_MAX; i++)
        if (s2s[i].daddr && s2s[i].daddr == daddr) return &s2s[i];
    return NULL;
}

// the slot of a device's Switch 2 Pro (its HID interface's)
static slot_t *s2_slot(uint8_t daddr) {
    for (int n = 0; n < CVPAD_MAX; n++)
        if (pads[n].driver == CVPAD_SWITCH2 && pads[n].daddr == daddr) return &pads[n];
    return NULL;
}

static bool s2_arm(s2_t *b) {
    if (b->in_busy) return true;
    if (!usbh_edpt_claim(b->daddr, b->ep_in)) return false;
    if (!usbh_edpt_xfer(b->daddr, b->ep_in, b->in, sizeof b->in)) {
        usbh_edpt_release(b->daddr, b->ep_in);
        return false;
    }
    b->in_busy = true;
    return true;
}

// sw2pro's send: a command out, with a receive waiting for the reply
static bool s2_send(void *ctx, const uint8_t *cmd, uint16_t len) {
    slot_t *s = ctx;
    s2_t *b = s2_of(s->daddr);
    if (b && b->configured && !b->out_busy && len <= sizeof b->out && s2_arm(b) &&
        usbh_edpt_claim(b->daddr, b->ep_out)) {
        memcpy(b->out, cmd, len);
        if (usbh_edpt_xfer(b->daddr, b->ep_out, b->out, len)) {
            b->out_busy = true;
            return true;
        }
        usbh_edpt_release(b->daddr, b->ep_out);
    }
    s->info.send_busy++;                // (no interface yet, or the endpoint busy: again next time)
    return false;
}

// the task's share for a Switch 2 Pro's slot: the start's next command, the
// time it has waited for a reply
static void s2_task(slot_t *s, uint32_t t) {
    s2_t *b = s2_of(s->daddr);
    if (b && b->configured && sw2pro_starting(&s->s2) && !b->in_busy) s2_arm(b);    // (a stray reply took the last)
    sw2pro_task(&s->s2, t, s2_send, s);
    // given up on: the receive left waiting for a reply that never came is
    // taken back, so the bus isn't kept busy with its NAKs till it's unplugged
    // (false: it has just finished, and its callback is on the way)
    if (b && b->in_busy && s->s2.step == SW2PRO_GAVE_UP && tuh_edpt_abort_xfer(b->daddr, b->ep_in)) b->in_busy = false;
}

bool cvpad_s2_init(void) {
    memset(s2s, 0, sizeof s2s);
    return true;
}

bool cvpad_s2_deinit(void) {
    memset(s2s, 0, sizeof s2s);
    return true;
}

uint16_t cvpad_s2_open(uint8_t rhport, uint8_t daddr, tusb_desc_interface_t const *itf, uint16_t max_len) {
    (void)rhport;
    if (itf->bInterfaceClass != 0xFF || itf->bAlternateSetting != 0 || max_len < sizeof *itf) return 0;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(daddr, &vid, &pid);
    if (!sw2pro_matches(vid, pid) || pt_claims(daddr, itf->bInterfaceNumber)) return 0;
    const uint8_t *p0 = (const uint8_t *)itf, *end = p0 + max_len, *p = tu_desc_next(p0);
    const tusb_desc_endpoint_t *out = NULL, *in = NULL;
    for (; p + 2 <= end && tu_desc_len(p) >= 2 && p + tu_desc_len(p) <= end; p = tu_desc_next(p)) {
        const uint8_t type = tu_desc_type(p);
        if (type == TUSB_DESC_INTERFACE || type == TUSB_DESC_INTERFACE_ASSOCIATION) break;
        if (type != TUSB_DESC_ENDPOINT || tu_desc_len(p) < sizeof(tusb_desc_endpoint_t)) continue;
        const tusb_desc_endpoint_t *ep = (const tusb_desc_endpoint_t *)p;
        if (ep->bmAttributes.xfer != TUSB_XFER_BULK) continue;
        if (tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN) {
            if (!in) in = ep;
        } else if (!out) {
            out = ep;
        }
    }
    if (!in || !out) {
        say("SW2 %u.%u NO BULK ENDPOINTS", daddr, itf->bInterfaceNumber);
        return 0;
    }
    s2_t *b = NULL;
    for (int i = 0; i < S2_MAX && !b; i++)
        if (!s2s[i].daddr) b = &s2s[i];
    if (!b) {
        say("SW2 %u.%u NO ROOM", daddr, itf->bInterfaceNumber);
        return 0;
    }
    if (!tuh_edpt_open(daddr, out) || !tuh_edpt_open(daddr, in)) {
        say("SW2 %u.%u ENDPOINTS NOT OPENED", daddr, itf->bInterfaceNumber);
        return 0;
    }
    memset(b, 0, sizeof *b);
    b->daddr = daddr;
    b->itf_num = itf->bInterfaceNumber;
    b->ep_out = out->bEndpointAddress;
    b->ep_in = in->bEndpointAddress;
    return (uint16_t)(p - p0);
}

bool cvpad_s2_set_config(uint8_t daddr, uint8_t itf_num) {
    s2_t *b = s2_of(daddr);
    if (b && b->itf_num == itf_num) {
        b->configured = true;
        if (!s2_slot(daddr)) say("SW2 %u.%u: ITS PAD HAS NO SLOT", daddr, itf_num);
    }
    usbh_driver_set_config_complete(daddr, itf_num);    // (every path: TinyUSB waits for it)
    return true;
}

bool cvpad_s2_xfer_cb(uint8_t daddr, uint8_t ep, xfer_result_t result, uint32_t n) {
    s2_t *b = s2_of(daddr);
    if (!b || (ep != b->ep_out && ep != b->ep_in)) return false;
    if (result != XFER_RESULT_SUCCESS && b->errors < 255) b->errors++;
    if (ep == b->ep_out) {
        b->out_busy = false;            // sent, or not: a reply that doesn't come starts it again
        return true;
    }
    b->in_busy = false;
    slot_t *s = s2_slot(daddr);
    if (result == XFER_RESULT_SUCCESS && s) {
        sw2pro_reply(&s->s2, b->in, (uint16_t)(n < sizeof b->in ? n : sizeof b->in), time_us_32());
        if (sw2pro_starting(&s->s2)) s2_arm(b);
    }
    return true;
}

void cvpad_s2_close(uint8_t daddr) {
    s2_t *b = s2_of(daddr);
    if (b) memset(b, 0, sizeof *b);
}
#endif

#if CVPAD_PT
// ---- pads the table has (cvpadtab.h): their vendor interface's class driver (cvpad_xi.h) ---------
// An interface that isn't HID, of a device the table has an entry for with
// it as its commands itf, is taken with its first OUT and IN endpoints (bulk
// or interrupt). The start (cvpadtab.c) runs from the task once the pad's HID
// interface has a slot: a send at a time, a receive waiting for the reply
// while it starts, as the Switch 2 Pro's own driver above does.

// The table: the menu chose its own (cvpt_use); a plugin takes the one the
// launch block says (cvlaunch.h, api 2), checked. Once: at cvpad_init(), or
// with cvusb at the first device.
static void pt_resolve(void) {
    if (cvpt_chosen()) return;
    uint8_t format = 0;
    uint32_t crc = 0;
    const uint32_t off = cvt_of(CVL_BLOCK, CVT_BLOCK, &format, &crc);
    const uint8_t *t = off && format == CVPT_FORMAT ? (const uint8_t *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + off) : NULL;
    cvpt_use(t && cvpt_u32(t + 12) == crc ? t : NULL);
}

// a table entry names this interface as its commands itf: no other driver
// takes it, even when the table's driver has no room for it
static bool pt_claims(uint8_t daddr, uint8_t itf_num) {
    pt_resolve();
    uint16_t vid = 0, pid = 0;
    tusb_desc_device_t dev;
    return cvpt_table() && tuh_vid_pid_get(daddr, &vid, &pid) && tuh_descriptor_get_device_local(daddr, &dev) &&
           cvpt_find(vid, pid, dev.bcdDevice, itf_num, true);
}

static ptv_t *ptv_of(uint8_t daddr) {
    for (int i = 0; i < CVPAD_MAX; i++)
        if (ptvs[i].daddr && ptvs[i].daddr == daddr) return &ptvs[i];
    return NULL;
}

static slot_t *pt_slot(uint8_t daddr) {
    for (int n = 0; n < CVPAD_MAX; n++)
        if (pads[n].driver == CVPAD_TABLE && pads[n].daddr == daddr) return &pads[n];
    return NULL;
}

static bool ptv_arm(ptv_t *v) {
    if (v->in_busy || !v->ep_in) return true;
    if (!usbh_edpt_claim(v->daddr, v->ep_in)) return false;
    if (!usbh_edpt_xfer(v->daddr, v->ep_in, v->in, sizeof v->in)) {
        usbh_edpt_release(v->daddr, v->ep_in);
        return false;
    }
    v->in_busy = true;
    return true;
}

// a control request's data, one at a time (as TinyUSB's control transfers are)
static uint8_t pt_cbuf[CVPT_SEND_MAX];
static uint8_t pt_cdaddr;               // the device it's for; 0: none under way
static bool pt_cin;                     // ...and it reads (its data the reply), or writes (no data: done)

static void pt_ctrl_done(tuh_xfer_t *x) {
    pt_cdaddr = 0;
    slot_t *s = &pads[x->user_data % CVPAD_MAX];
    const uint32_t n = pt_cin && x->actual_len <= sizeof pt_cbuf ? x->actual_len : 0;
    if (x->result == XFER_RESULT_SUCCESS && s->driver == CVPAD_TABLE && s->daddr == x->daddr)
        cvpt_reply(&s->pt, CVPT_SRC_CTRL, pt_cbuf, (uint16_t)n, time_us_32());
}

// a feature report (SET_REPORT to its HID interface: d[0] its ID, 0 none) or a control request (d: its setup, then data)
static bool pt_ctrl(slot_t *s, uint8_t ep, const uint8_t *d, uint16_t len) {
    tusb_control_request_t req;
    if (pt_cdaddr) return false;
    if (ep == CVPT_EP_FEATURE) {
        tuh_itf_info_t itf;
        if (!tuh_hid_itf_get_info(s->daddr, s->idx, &itf)) return false;
        const uint16_t skip = d[0] ? 0 : 1;   // (with no ID, the report alone)
        req.bmRequestType = 0x21;
        req.bRequest = 0x09;                // SET_REPORT
        req.wValue = (uint16_t)(0x0300 | d[0]);
        req.wIndex = itf.desc.bInterfaceNumber;
        req.wLength = (uint16_t)(len - skip);
        memcpy(pt_cbuf, d + skip, req.wLength);
    } else {
        memcpy(&req, d, 8);
        if (req.wLength > sizeof pt_cbuf || (!(req.bmRequestType & 0x80) && req.wLength != len - 8)) return false;
        memcpy(pt_cbuf, d + 8, (size_t)(len - 8));
    }
    pt_cin = req.bmRequestType & 0x80;
    tuh_xfer_t x = {.daddr = s->daddr, .ep_addr = 0, .setup = &req, .buffer = pt_cbuf,
                    .complete_cb = pt_ctrl_done, .user_data = (uintptr_t)(s - pads)};
    pt_cdaddr = s->daddr;
    if (tuh_control_xfer(&x)) return true;
    pt_cdaddr = 0;
    return false;
}

// cvpadtab's send: to the vendor interface (a receive waiting for the reply
// first), as an output report, a feature report or a control request
static bool pt_send(void *ctx, uint8_t ep, const uint8_t *d, uint16_t len) {
    slot_t *s = ctx;
    bool ok = false;
    if (ep == CVPT_EP_VOUT) {
        ptv_t *v = ptv_of(s->daddr);
        if (v && v->configured && v->ep_out && !v->out_busy && len <= sizeof v->out && ptv_arm(v) &&
            usbh_edpt_claim(v->daddr, v->ep_out)) {
            memcpy(v->out, d, len);
            ok = usbh_edpt_xfer(v->daddr, v->ep_out, v->out, len);
            if (ok) v->out_busy = true;
            else usbh_edpt_release(v->daddr, v->ep_out);
        }
    } else if (ep == CVPT_EP_HID_OUT) {
        ok = tuh_hid_send_ready(s->daddr, s->idx) && tuh_hid_send_report(s->daddr, s->idx, d[0], d + 1, len - 1);
    } else {
        ok = pt_ctrl(s, ep, d, len);
    }
    if (!ok) s->info.send_busy++;       // (no interface yet, or busy: again next time)
    return ok;
}

// the task's share for a table pad's slot: the start's next op, a receive
// kept waiting while it starts, taken back once it's given up on
static void pt_task(slot_t *s, uint32_t t) {
    ptv_t *v = ptv_of(s->daddr);
    if (v && v->configured && cvpt_starting(&s->pt) && !v->in_busy) ptv_arm(v);    // (a stray reply took the last)
    cvpt_task(&s->pt, t, pt_send, s);
    if (v && v->in_busy && s->pt.state == CVPT_GAVE_UP && tuh_edpt_abort_xfer(v->daddr, v->ep_in)) v->in_busy = false;
}

bool cvpad_pt_init(void) {
    memset(ptvs, 0, sizeof ptvs);
    pt_cdaddr = 0;
    return true;
}

bool cvpad_pt_deinit(void) { return cvpad_pt_init(); }

uint16_t cvpad_pt_open(uint8_t rhport, uint8_t daddr, tusb_desc_interface_t const *itf, uint16_t max_len) {
    (void)rhport;
    if (itf->bInterfaceClass == TUSB_CLASS_HID || itf->bAlternateSetting != 0 || max_len < sizeof *itf) return 0;
    if (!pt_claims(daddr, itf->bInterfaceNumber)) return 0;
    const uint8_t *p0 = (const uint8_t *)itf, *end = p0 + max_len, *p = tu_desc_next(p0);
    const tusb_desc_endpoint_t *out = NULL, *in = NULL;
    for (; p + 2 <= end && tu_desc_len(p) >= 2 && p + tu_desc_len(p) <= end; p = tu_desc_next(p)) {
        const uint8_t type = tu_desc_type(p);
        if (type == TUSB_DESC_INTERFACE || type == TUSB_DESC_INTERFACE_ASSOCIATION) break;
        if (type != TUSB_DESC_ENDPOINT || tu_desc_len(p) < sizeof(tusb_desc_endpoint_t)) continue;
        const tusb_desc_endpoint_t *ep = (const tusb_desc_endpoint_t *)p;
        if (ep->bmAttributes.xfer != TUSB_XFER_BULK && ep->bmAttributes.xfer != TUSB_XFER_INTERRUPT) continue;
        if (tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN) {
            if (!in) in = ep;
        } else if (!out) {
            out = ep;
        }
    }
    ptv_t *v = NULL;
    for (int i = 0; i < CVPAD_MAX && !v; i++)
        if (!ptvs[i].daddr) v = &ptvs[i];
    if (!out || !v || !tuh_edpt_open(daddr, out) || (in && !tuh_edpt_open(daddr, in))) {
        say("TABLE %u.%u: %s", daddr, itf->bInterfaceNumber, !out ? "NO OUT ENDPOINT" : !v ? "NO ROOM" : "NOT OPENED");
        return 0;
    }
    memset(v, 0, sizeof *v);
    v->daddr = daddr;
    v->itf_num = itf->bInterfaceNumber;
    v->ep_out = out->bEndpointAddress;
    v->ep_in = in ? in->bEndpointAddress : 0;
    return (uint16_t)(p - p0);
}

bool cvpad_pt_set_config(uint8_t daddr, uint8_t itf_num) {
    ptv_t *v = ptv_of(daddr);
    if (v && v->itf_num == itf_num) {
        v->configured = true;
        if (!pt_slot(daddr)) say("TABLE %u.%u: ITS PAD HAS NO SLOT", daddr, itf_num);
    }
    usbh_driver_set_config_complete(daddr, itf_num);    // (every path: TinyUSB waits for it)
    return true;
}

bool cvpad_pt_xfer_cb(uint8_t daddr, uint8_t ep, xfer_result_t result, uint32_t n) {
    ptv_t *v = ptv_of(daddr);
    if (!v || (ep != v->ep_out && ep != v->ep_in)) return false;
    if (result != XFER_RESULT_SUCCESS && v->errors < 255) v->errors++;
    if (ep == v->ep_out) {
        v->out_busy = false;            // sent, or not: a reply that doesn't come starts it again
        return true;
    }
    v->in_busy = false;
    slot_t *s = pt_slot(daddr);
    if (result == XFER_RESULT_SUCCESS && s) {
        cvpt_reply(&s->pt, CVPT_SRC_VIN, v->in, (uint16_t)(n < sizeof v->in ? n : sizeof v->in), time_us_32());
        if (cvpt_starting(&s->pt)) ptv_arm(v);
    }
    return true;
}

void cvpad_pt_close(uint8_t daddr) {
    ptv_t *v = ptv_of(daddr);
    if (v) memset(v, 0, sizeof *v);
    if (pt_cdaddr == daddr) pt_cdaddr = 0;      // (its control request won't finish now)
}
#endif

#if CVPAD_XI && !defined(CVPAD_OWN_APP_DRIVERS) && !(defined(CVUSB) && CVUSB_MIDI_IN)
// TinyUSB's application drivers: cvpad's three (cvpad_xi.h; with cvusb's
// MIDI_IN, cvusb_midih.c has them beside its own)
static const usbh_class_driver_t app_drivers[] = {CVPAD_DRIVERS};
usbh_class_driver_t const *usbh_app_driver_get_cb(uint8_t *driver_count) {
    *driver_count = (uint8_t)(sizeof app_drivers / sizeof app_drivers[0]);
    return app_drivers;
}
#endif

#ifdef CVUSB
void cvpad_poll(uint32_t now_us) { pads_task(now_us); }
#else
// The task: TinyUSB's events, an enumeration's next step, the Switch pads'
// start. Nothing in it waits (sdk/tinyusb's TinyUSB defers an enumeration's
// delays; the pico-sdk's 0.18 sleeps through them, 450 ms at a time).
static void task(void) {
    const uint32_t t0 = time_us_32();
    tuh_task_ext(0, false);
    // The clock for swpro_task() is read after TinyUSB's callbacks, which
    // stamp a report with theirs: with an earlier one, "now - the last
    // report" wraps to four thousand seconds and the pad is started over
    // each time a report and the task meet (NES 0.4.3 and 0.4.4 did that:
    // "NO REPORTS FOR 1 S" a moment after READY, for ever).
    const uint32_t t = time_us_32();
    pads_task(t);
    if (tick_fn) tick_fn();
    const uint32_t us = time_us_32() - t0;
    if (us > task_max_us) task_max_us = us;
}

#if TUSB_VERSION_NUMBER >= 2100
static bool on_timer(repeating_timer_t *rt) {
    (void)rt;
    task();
    return true;
}
#endif

void cvpad_init(void) {
    memset(pads, 0, sizeof pads);
#if CVPAD_PT
    memset(ptvs, 0, sizeof ptvs);
    pt_resolve();                       // (the table checked now, not in the timer's interrupt)
#endif
#if CVPAD_XI
    memset(xis, 0, sizeof xis);
#endif
#if CVPAD_S2
    memset(s2s, 0, sizeof s2s);
#endif
    tusb_rhport_init_t host = {.role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_AUTO};
    tusb_init(0, &host);
    // The task every millisecond, from a timer's interrupt on this core, so
    // the pads are read at their own rate (a Switch Pro reports every 8 ms)
    // whatever the plugin's loop is doing: an emulator's frame is 10 ms
    // with no call in it. Everything that touches TinyUSB runs in that one
    // context (never call tuh_* from the plugin's loop).
    // (Not with the pico-sdk's TinyUSB 0.18: its enumeration sleeps, which
    // an interrupt can't. There the plugin's loop calls cvpad_task().)
#if TUSB_VERSION_NUMBER >= 2100
    timer_on = add_repeating_timer_us(-TICK_US, on_timer, NULL, &timer);
#endif
}

// The port let go of (the menu, which is a USB device again when no pad is
// there): the task's timer stopped, then TinyUSB's host. Not from the
// timer's interrupt.
void cvpad_stop(void) {
#if TUSB_VERSION_NUMBER >= 2100
    if (timer_on) cancel_repeating_timer(&timer);
#endif
    timer_on = false;
    if (tuh_inited()) tuh_deinit(0);
    memset(pads, 0, sizeof pads);
#if CVPAD_PT
    memset(ptvs, 0, sizeof ptvs);
#endif
#if CVPAD_XI
    memset(xis, 0, sizeof xis);
#endif
#if CVPAD_S2
    memset(s2s, 0, sizeof s2s);
#endif
}

void cvpad_drop(void) {
#if TUSB_VERSION_NUMBER >= 2100
    if (timer_on) cancel_repeating_timer(&timer);
#endif
    timer_on = false;
}

void cvpad_task(void) {
    if (!timer_on && tuh_inited()) task();  // (no timer to be had: the caller's loop it is)
}

uint32_t cvpad_task_max_us(void) { return task_max_us; }
#endif

bool cvpad_seen(void) { return seen; }

void cvpad_set_log(void (*fn)(const char *line)) {
    log_fn = fn;
#if CVPAD_PT
    cvpt_set_log(fn);
#endif
}

#ifndef CVUSB
void cvpad_set_tick(void (*fn)(void)) { tick_fn = fn; }
#endif

bool cvpad_get(int n, gamepad_t *p) {
    if (n < 0 || n >= CVPAD_MAX) return false;
    slot_t *s = &pads[n];
    const uint32_t irq = save_and_disable_interrupts();     // the timer's task writes them
    const bool ok = s->driver != CVPAD_NONE && s->live;
    if (ok) {
        *p = *pad_of(s);
        // a button pressed and let go since the last call still counts once
        p->buttons |= s->latched;
        s->latched = 0;
    }
    restore_interrupts(irq);
    return ok;
}

bool cvpad_held(uint32_t buttons) {
    bool held = false;
    const uint32_t irq = save_and_disable_interrupts();
    for (int n = 0; n < CVPAD_MAX && !held; n++) {
        const slot_t *s = &pads[n];
        if (s->driver == CVPAD_NONE || !s->live) continue;
        const uint32_t b = pad_of(s)->buttons;
        held = (b & buttons) == buttons;
    }
    restore_interrupts(irq);
    return held;
}

bool cvpad_info(int n, cvpad_info_t *out) {
    if (n < 0 || n >= CVPAD_MAX) return false;
    slot_t *s = &pads[n];
    const uint32_t irq = save_and_disable_interrupts();
    const bool ok = s->driver != CVPAD_NONE;
    if (ok) {
        *out = s->info;
#if CVPAD_XI
        if (s->driver == CVPAD_XINPUT) {
            const xi_t *e = &xis[s->xi];
            *out = e->info;
            out->xtype = e->x.type;
            out->player = e->x.player;
            out->present = e->x.present;
            out->step = e->x.step;
            out->restarts = e->x.restarts;
        }
#endif
        out->driver = s->driver;
        out->daddr = s->daddr;
        out->idx = s->idx;
        out->live = s->live;
        out->pad = *pad_of(s);
        out->now_us = time_us_32();
        if (s->driver == CVPAD_SWITCH) {
            out->step = (uint8_t)s->sw.step;
            out->tries = s->sw.tries;
            out->restarts = s->sw.restarts;
            memcpy(out->result, s->sw.result, sizeof out->result);
            out->start_us = s->sw.ready_us ? s->sw.ready_us - s->sw.init_us : 0;
            out->calibrated = s->sw.calibrated[0] && s->sw.calibrated[1];
            out->player = s->sw.player;
        }
#if CVPAD_S2
        if (s->driver == CVPAD_SWITCH2) {
            const sw2pro_t *w = &s->s2;
            const s2_t *b = s2_of(s->daddr);
            out->step = w->step;
            out->tries = w->starts;
            out->restarts = w->restarts;
            out->start_us = w->ready_us ? w->ready_us - w->init_us : 0;
            out->calibrated = w->calibrated[0] && w->calibrated[1];
            out->player = w->player;
            out->extra = w->extra;
            out->sent = w->sent;
            out->by_id[1] = w->replies;
            memset(out->result, 0, sizeof out->result);
            out->result[0] = w->lost;
            out->result[1] = (uint8_t)(w->timeouts < 255 ? w->timeouts : 255);
            out->result[2] = (uint8_t)(w->stray < 255 ? w->stray : 255);
            out->result[3] = b ? b->errors : 0;
            out->present = b && b->configured;
        }
#endif
        if (s->driver == CVPAD_TABLE) {
            const cvpt_t *w = &s->pt;
#if CVPAD_PT
            const ptv_t *v = ptv_of(s->daddr);
#else
            const void *v = NULL;
#endif
            out->step = cvpt_step(w);
            out->tries = w->starts;
            out->restarts = w->restarts;
            out->start_us = w->ready_us ? w->ready_us - w->init_us : 0;
            out->calibrated = (w->calibrated & w->cal_want) == w->cal_want;
            out->player = w->player;
            out->extra = w->extra;
            out->sent = w->sent;
            out->by_id[1] = w->replies;
            memset(out->result, 0, sizeof out->result);
            out->result[0] = w->lost;
            out->result[1] = (uint8_t)(w->timeouts < 255 ? w->timeouts : 255);
            out->result[2] = (uint8_t)(w->stray < 255 ? w->stray : 255);
#if CVPAD_PT
            out->result[3] = v ? v->errors : 0;
            out->present = cvpt_cmd_itf(w->e) == 0xFF || (v && v->configured);
#else
            (void)v;
#endif
        }
    }
    restore_interrupts(irq);
    return ok;
}

void cvpad_info_lap(int n) {
    if (n < 0 || n >= CVPAD_MAX) return;
    pads[n].info.gap_max_us = 0;
#if CVPAD_XI
    if (pads[n].driver == CVPAD_XINPUT) xis[pads[n].xi].info.gap_max_us = 0;
#endif
}

int cvpad_count(void) {
    int k = 0;
    for (int n = 0; n < CVPAD_MAX; n++) k += pads[n].driver != CVPAD_NONE;
    return k;
}

const char *cvpad_kind(int n) {
    if (n < 0 || n >= CVPAD_MAX) return NULL;
    switch (pads[n].driver) {
    case CVPAD_SWITCH: return "SWITCH PRO";
    case CVPAD_SWITCH2: return "SWITCH 2 PRO";
    case CVPAD_HID: return "HID PAD";
    case CVPAD_TABLE: return cvpt_name(pads[n].pt.e);
#if CVPAD_XI
    case CVPAD_XINPUT: return xinput_kind(xis[pads[n].xi].x.type);
#endif
    }
    return NULL;
}

// The d-pad when it holds a direction, else the left stick: a stick resting
// off its centre (or one that never gave its calibration) can't cancel or
// add to a d-pad press.
uint32_t cvpad_dirs(const gamepad_t *p) {
    uint32_t d = p->buttons & (GP_UP | GP_DOWN | GP_LEFT | GP_RIGHT);
    if (!d) {
        if (p->ly > STICK_DIR) d |= GP_UP;
        if (p->ly < -STICK_DIR) d |= GP_DOWN;
        if (p->lx < -STICK_DIR) d |= GP_LEFT;
        if (p->lx > STICK_DIR) d |= GP_RIGHT;
    }
    if ((d & (GP_UP | GP_DOWN)) == (GP_UP | GP_DOWN)) d &= ~(uint32_t)(GP_UP | GP_DOWN);
    if ((d & (GP_LEFT | GP_RIGHT)) == (GP_LEFT | GP_RIGHT)) d &= ~(uint32_t)(GP_LEFT | GP_RIGHT);
    return d;
}
