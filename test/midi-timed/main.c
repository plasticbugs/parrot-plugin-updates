// test/midi-timed: MIDI on time (cvusb.h's MIDI_TIMED, cvmidiq.h). Not an
// example to copy: a plugin for test/run.sh and sim/test.sh.
//
// Once there is somewhere to send MIDI (a computer took the cart, or a MIDI
// device on the hub has played something), it plays 16 steps of 50 ms from
// a cvmidi_clock_t, with a lead of 100 ms: note 60 + step on at each even
// step and off at the odd one after. After steps 3 and 9 the loop is busy
// for 80 ms (busy_wait_us), so the steps due meanwhile are made late, two
// at once. With the lead each message still goes out at its step's time
// plus 100 ms, which the timer's lines in log.txt show, and the note at the
// end says so:
//
//   note "timed 16 late 0 dropped 0"
//
// the messages that went out, the most one went out late (in ms, from
// cvusb_midi_late_max()) and the messages dropped. Before that the note is
// "timed waiting", then "timed playing".
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "cvkernel.h"
#include "cvmidiq.h"
#include "cvscreen.h"
#include "cvusb.h"
#include "handoff.h"
#include "mailbox.h"             // REPORT_KIND_*
#include "rom_image.h"

#define STEPS   16
#define STEP_US 50000
#define LEAD_US 100000
#define BUSY_US 80000

static cvs_t screen;
static uint8_t list[CVS_LIST_MAX];
static char line[64];

static void note(const char *s) {
    cvk_note(s);
    snprintf(line, sizeof line, "%s", s);
}

static void draw(canvas_t *c, bool all, void *ctx) {
    (void)all;
    (void)ctx;
    cvs_line(c, 16, 16, 224, "MIDI TIMED TEST", C_LYELLOW, C_BLACK, 1);
    cvs_line(c, 16, 40, 224, cvusb_mode_name(cvusb_mode()), C_WHITE, C_BLACK, 1);
    cvs_line(c, 0, 64, 256, line, C_LGREEN, C_BLACK, 1);
}

int main(void) {
    static const cvk_config_t cfg = {rom_image, addr_line, data_bit, handoff_bin, HANDOFF_BIN_LEN};
    cvk_start(&cfg);
    cvs_init(&screen);
    cvusb_start();
    cvusb_midi_lead(LEAD_US);
    note("timed waiting");
    cvmidi_clock_t clk = {0};
    int step = 0;
    uint32_t sent = 0, t_screen = 0, t_end = 0;
    bool done = false;
    for (;;) {
        const uint32_t t = time_us_32();
        cvk_task(t);
        cvusb_task();
        int kind;
        uint8_t bits;
        while (cvk_report(t, &kind, &bits))
            if (kind == REPORT_KIND_HELLO || kind == REPORT_KIND_ACK) cvs_report(&screen, kind == REPORT_KIND_HELLO, bits & 31, t);
        uint8_t in[3];
        while (cvusb_midi_read(in) > 0) {}  // (what comes in isn't wanted)

        cvusb_status_t st;
        cvusb_status(&st);
        if (!clk.on && step == 0 && st.midi) {
            cvmidi_clock_start(&clk, t, STEP_US);
            note("timed playing");
        }
        uint32_t at;
        while (step < STEPS && cvmidi_clock_next(&clk, time_us_32(), &at)) {
            const uint8_t m[3] = {(uint8_t)(step & 1 ? 0x80 : 0x90), (uint8_t)(60 + step / 2), (uint8_t)(step & 1 ? 0 : 100)};
            if (cvusb_midi_send_at(at, m, 3)) sent++;
            step++;
            if (step == STEPS) {
                cvmidi_clock_stop(&clk);
                t_end = at + LEAD_US + 10000;   // the last one out, and a little more
            }
            if (step == 4 || step == 10) busy_wait_us(BUSY_US);   // busy: the next steps come late
        }
        if (step == STEPS && !done && (int32_t)(time_us_32() - t_end) >= 0) {
            done = true;
            char s[64];
            snprintf(s, sizeof s, "timed %lu late %lu dropped %lu", (unsigned long)sent,
                     (unsigned long)(cvusb_midi_late_max() / 1000), (unsigned long)cvusb_midi_dropped());
            note(s);
        }

        if (t - t_screen >= 20000) {
            t_screen = t;
            const size_t n = cvs_update(&screen, draw, NULL, list, sizeof list, t);
            if (n) cvk_list(list, n, screen.out_full, screen.seq);
        }
    }
}
