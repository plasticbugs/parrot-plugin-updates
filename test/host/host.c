// host.c -- a plugin's own main.c, run on the Mac.
//
// The plugin is compiled as it is (its main() renamed plugin_main), with
// this file in place of the cart: the SDK's functions it calls are here,
// answered by models of the console, the card, the pads and the PSRAM.
//
//   the console    the two kernels as their sources describe them: the
//                  screen kernel runs each VDP write list a frame after it
//                  was sent, says HELLO and ACK, and reports the controller
//                  (cvkernel.h); the frame kernel takes one list a TV frame,
//                  and each list's time is added up by gbkernel.asm's costs
//                  (cvframes.h). Their VRAM becomes the PNGs.
//   the card       a disk image (PC_CARD), through the SDK's own file system
//   the launch     PC_OPEN=/PATH/ON/THE/CARD: a launch block, as the menu makes it;
//                  PC_NEED0=/PATH ... PC_NEED3: the files the plugin needs
//                  (cvplugin's NEEDS) as the menu found them, for cvsd_need();
//                  PC_LIGHT_OFF=1: the menu's Light setting is off. The block is
//                  CVL_BLOCK too (include/host_cvl.h), for cvl_light_off(CVL_BLOCK)
//   the inputs     PC_SCRIPT, below
//   Wi-Fi (NET)    PC_NET=PATH: a Parrot Wi-Fi adapter, as test/wifi's model
//                  of it listening on the Unix socket PATH ("NET" below)
//   a Pico's UF2   PC_PICO=boot|wrong|rp2040, PC_STICK=1, PC_NET_AFTER=PATH,
//   (PICO_UF2)     PC_PICO_CHIP=A2|A3, PC_PICO_CREDS=FILE: drives on the hub
//                  ("PICO_UF2" below)
//   power cuts     PC_CUT_WRITES=N: the power goes off after N card writes
//
// The clock moves on 100 us with each time_us_32() call and by what a sleep
// or the card takes; the pico-sdk's alarms and repeating timers run on it
// (include/pico/time.h).
//
// It ends at PC_END milliseconds, as if RESET had been pressed, or when the
// script holds both fire buttons and * (joy=fire+fire2 key=*), or a USB
// pad's Select and Start (pad=minus+plus), for 2 seconds (cvhome.h). The
// plugin's exit function (cvk_on_exit, cvf_on_exit) runs then, as on the
// cart, with its time on this clock: past it, the watchdog's reboot cuts it
// off and the run fails. Then the screen
// is written to PC_OUT/screen.png (256x192, the size a registry screenshot
// must be), what happened to PC_OUT/log.txt, and every list the plugin sent
// to PC_OUT/lists.bin, which tools/mame-replay.sh plays to the real kernel
// in MAME. A screen plugin's sound, which isn't in its lists, goes to
// PC_OUT/sound.bin, which mame-replay.sh plays when it records a WAV and
// tools/listlevel.py measures (tools/loudness.sh does both).
//
// A run also has a limit on this computer's clock: PC_WALL seconds (600 if
// not set, 0 for none). Past it the run fails and stops, so a plugin stuck
// in a loop, or a sanitizer stuck on its way out, can't hold a test run
// or a CI job for hours.
//
// PC_SCRIPT is "MS:WHAT=VALUE ..." in time order, the words apart by spaces
// or new lines (so a script file can be given as it is: "$(cat FILE)"):
//   joy=up+fire        the stick and fire buttons held (up down left right fire fire2); joy= lets go
//   key=5              the keypad key held (0-9 * #); key= lets go
//   joy2=... key2=...  the same for controller 2 (the frame kernel reads it with CONTROLLER2)
//   pad=south+left     a USB pad plugged in, holding these (up down left right south east west
//                      north l r zl zr minus plus home capture ls rs); pad=off unplugs it
//   lstick=X,Y rstick=X,Y   its sticks, -2048..2047
//   padkind=hid        what it is: switch (a Switch Pro Controller, the default), hid,
//                      xbox360, xbox360w, xboxone or xbox
//   pad2=... lstick2=... rstick2=... pad2kind=...   the same for USB pad 2
//   keydown=04 keyup=04     a USB keyboard's key, by HID usage (hex); E0-E7 are the modifiers
//   mods=02            the keyboard's modifiers held (hex, HID's bits: 02 left shift); mods=0 lets go
//   type=RUN\r        text typed on a US keyboard, a key every typems (50 ms: down, then
//                      up halfway), with Shift where it's needed. \s is a space, \r a
//                      Return, \t a Tab, \b a Backspace, \e an Escape and \\ a backslash.
//                      The words after it go on at the times they give while it types
//   typems=120         the time for each key that type= presses from now on
//   mouse=DX,DY,BUTTONS[,WHEEL]   a USB mouse
//   midiin=90,3C,64    MIDI that comes in (hex bytes): from a MIDI device on a hub when the
//                      port is a host, from the computer when it is a device
//   computer=0|1|ask   the USB port as a device: a computer is listening (1 from the start);
//                      ask: one is there and asking its user, and never takes the cart
//   net=off|on         the Wi-Fi adapter unplugged, and plugged in again (NET, with PC_NET)
//   pico=boot|wrong|rp2040|off   a Pico in its USB bootloader plugged in, or pulled out (PICO_UF2)
//   stick=on|off       a USB stick plugged in, or pulled out (PICO_UF2)
//   snap=NAME          PC_OUT/NAME.png now
//   simkey=... simpad=... and the other sim* words: the simulator's own (sim/input.c)
// Each word is done at its millisecond, on the plugin's next SDK call after
// it. The console reads its controllers once a TV frame, so joy= and key=
// reach the plugin at the next frame; USB and MIDI words land between frames.
// A TV frame here is 16,683 us (FRAME_US, 59.94 a second), so the model's
// frame n starts at n * 16.683 ms. MAME's ColecoVision frame is 59,736 Z80
// cycles, 16,688 us, which drifts from it by a frame every 3,300 or so.
// tools/pcscript.py turns tools/mame-compare's input scripts into these
// words and back.
// The words go in time order: one with an earlier time than the word before
// it stops the run with an error, as does a word or a name it doesn't know.
//
// The plugin's USB features (cvusb.h) are the ones its CMakeLists.txt turns
// on: build.sh reads cvcart_features() (with plugin.cmake, as the simulator
// does) and builds this file with the same CVUSB_* switches. The port is
// chosen as cvusb.c chooses it: with MIDI_OUT, a device first, taken by a
// computer 0.3 s in, and a host at 1.5 s if none took it.
//
// A frame plugin built with parrotcart_frames(TARGET CONTROLLER2) is built
// here with CVF_CTRL2 (plugin.cmake reads it): its kernel reads controller
// 2 too, which puts each list 179 T later in its frame (660 for the start,
// not 480), and lists.bin says so for tools/mame-replay.sh.
//
// A frame plugin whose lists run back to back, a sample clock for its sound
// (parrotcart_frames(TARGET BACK_TO_BACK), or PC_BACK_TO_BACK=1), is built
// with CVF_BACK_TO_BACK: a list may then run past its frame, and the model
// checks instead that the console goes straight from it into the next
// (below, "Back to back").
//
// It exits 1 if the plugin broke a rule the models can see: a bad list, a
// list sent before the last was taken, three colours in an 8-pixel run, a
// frame list longer than its frame (or, back to back, shorter than one).

// pread, pwrite and strdup are POSIX. Under -std=c11, Linux's C library
// declares them only when asked (macOS's always does).
#define _DEFAULT_SOURCE
#include <ctype.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <zlib.h>
#include <errno.h>
#ifndef _WIN32
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#endif

#include "pico/stdlib.h"

#include "cvdiag.h"
#include "cvframes.h"
#include "cvheap.h"
#include "cvhome.h"
#include "cvkernel.h"
#include "cvpad.h"
#include "cvpsram.h"
#include "cvscreen.h"
#include "cvsd.h"
#include "cvusb.h"
#include "cvusb_midi.h"
#include "cvnet_pvt.h"
#include "cvpico.h"
#include "cvpico_pvt.h"
#if CVUSB_MIDI_TIMED
#include "cvmidiq.h"
#endif
#include "cvxip.h"
#include "hardware/watchdog.h"
#include "mailbox.h"
#include "tms9918.h"

int plugin_main(void);

// ---- the simulator's hooks --------------------------------------------------------
// sim/model.c builds this file into the simulator (sim/README.md) with these
// defined; here they do nothing.
#ifndef SIM_HOOKS
#define SIM_FRAME()                 // a TV frame has run, its list too
#define SIM_PSG(bytes, n, t)        // the frame kernel writes n PSG bytes, t Z80 cycles into the frame
#define SIM_MAILBOX()               // the plugin publishes the mailbox: mbox is new, mbox_live old
#define SIM_FAIL()                  // a rule broken (fail() has said which)
#define SIM_END()                   // the end, just before the exit
#define SIM_MIDI(bytes, n, to_dev)  // the plugin sends n MIDI bytes: to a computer, or to the MIDI device
#define SIM_EVENT(what, v) false    // a script word the models don't know: the simulator's, if it takes it
#define SIM_SOUND_FILE() true       // whether a screen plugin's sound goes to sound.bin
#endif

// ---- the test's clock, log and end -----------------------------------------------
#define FRAME_US 16683
static uint64_t now_us = 1000;
static uint64_t end_us = 3000000;
static const char *out_dir = ".";
static FILE *log_file, *listf, *soundf;
static int fails;
static uint64_t t_task;        // the last cvk_task()/cvf_task(): see polled()
static bool home_off;           // cvk_home(false) / cvf_home(false)
static const char *end_why;     // the controllers' way back to the menu, if that ended it
static bool task_failed;
static void console_step(void);

static void logline(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(log_file, "%6u ", (unsigned)(now_us / 1000));
    vfprintf(log_file, fmt, ap);
    fputc('\n', log_file);
    va_end(ap);
}

static void fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("FAIL at %u ms: ", (unsigned)(now_us / 1000));
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    va_start(ap, fmt);
    fprintf(log_file, "%6u FAIL ", (unsigned)(now_us / 1000));
    vfprintf(log_file, fmt, ap);
    fputc('\n', log_file);
    va_end(ap);
    fails++;
    SIM_FAIL();
}

static void exit_watchdog(void);
uint32_t time_us_32(void) { now_us += 100; exit_watchdog(); return (uint32_t)now_us; }
uint64_t time_us_64(void) { now_us += 100; exit_watchdog(); return now_us; }
static void clock_to(uint64_t t);
void sleep_ms(uint32_t ms) { clock_to(now_us + (uint64_t)ms * 1000); }
void sleep_us(uint64_t us) { clock_to(now_us + us); }
void busy_wait_us(uint64_t us) { clock_to(now_us + us); }

// ---- the pico-sdk's alarms and repeating timers (pico/time.h) ----------------------
// Each callback runs once its time has come, from console_step() (the SDK's
// task and console calls) or a sleep, earliest first. A callback that calls
// the SDK itself doesn't start the next one inside it.
#define TIMERS 16                       // the pico-sdk's default alarm pool has 16
static struct {
    alarm_id_t id;                      // 0: free
    uint64_t at;                        // when it is due
    alarm_callback_t alarm;             // an alarm's callback, or
    repeating_timer_t *rt;              // a repeating timer
    void *user;
} timers[TIMERS];
static alarm_id_t timer_last_id;
static bool timers_running;

static alarm_id_t timer_add(uint64_t at, alarm_callback_t alarm, repeating_timer_t *rt, void *user) {
    for (int i = 0; i < TIMERS; i++) {
        if (timers[i].id) continue;
        timer_last_id = timer_last_id == INT32_MAX ? 1 : timer_last_id + 1;
        timers[i].id = timer_last_id;
        timers[i].at = at;
        timers[i].alarm = alarm;
        timers[i].rt = rt;
        timers[i].user = user;
        return timer_last_id;
    }
    return -1;
}

static bool timer_cancel(alarm_id_t id) {
    for (int i = 0; i < TIMERS; i++)
        if (id > 0 && timers[i].id == id) {
            timers[i].id = 0;
            return true;
        }
    return false;
}

static int timer_due(uint64_t by) {     // the earliest timer due by then, or -1
    int k = -1;
    for (int i = 0; i < TIMERS; i++)
        if (timers[i].id && timers[i].at <= by && (k < 0 || timers[i].at < timers[k].at)) k = i;
    return k;
}

static void timers_run(void) {
    if (timers_running) return;
    timers_running = true;
    for (int n = 0, k; n < 100000 && (k = timer_due(now_us)) >= 0; n++) {
        const alarm_id_t id = timers[k].id;
        const uint64_t due = timers[k].at;
        if (timers[k].rt) {
            repeating_timer_t *rt = timers[k].rt;
            const bool again = rt->callback(rt);
            if (timers[k].id != id) continue;   // cancelled in its callback
            if (!again) timers[k].id = 0;
            else timers[k].at = rt->delay_us < 0 ? due + (uint64_t)-rt->delay_us : now_us + (uint64_t)rt->delay_us;
        } else {
            const int64_t r = timers[k].alarm(id, timers[k].user);
            if (timers[k].id != id) continue;
            if (!r) timers[k].id = 0;
            else timers[k].at = r < 0 ? due + (uint64_t)-r : now_us + (uint64_t)r;
        }
    }
    timers_running = false;
}

// the clock on to t, and each timer due on the way at its own time
static void clock_to(uint64_t t) {
    int k;
    while (!timers_running && (k = timer_due(t)) >= 0) {
        if (timers[k].at > now_us) now_us = timers[k].at;
        timers_run();
    }
    if (t > now_us) now_us = t;
    exit_watchdog();
}

alarm_id_t add_alarm_at(absolute_time_t t, alarm_callback_t callback, void *user_data, bool fire_if_past) {
    if (t <= now_us && !fire_if_past) return 0;
    return timer_add(t, callback, NULL, user_data);
}
alarm_id_t add_alarm_in_us(uint64_t us, alarm_callback_t callback, void *user_data, bool fire_if_past) {
    return add_alarm_at(now_us + us, callback, user_data, fire_if_past);
}
alarm_id_t add_alarm_in_ms(uint32_t ms, alarm_callback_t callback, void *user_data, bool fire_if_past) {
    return add_alarm_at(now_us + (uint64_t)ms * 1000, callback, user_data, fire_if_past);
}
bool cancel_alarm(alarm_id_t id) { return timer_cancel(id); }

bool add_repeating_timer_us(int64_t delay_us, repeating_timer_callback_t callback, void *user_data, repeating_timer_t *out) {
    if (!delay_us) delay_us = 1;
    out->delay_us = delay_us;
    out->pool = NULL;
    out->callback = callback;
    out->user_data = user_data;
    out->alarm_id = timer_add(now_us + (uint64_t)(delay_us < 0 ? -delay_us : delay_us), NULL, out, user_data);
    return out->alarm_id > 0;
}
bool cancel_repeating_timer(repeating_timer_t *timer) {
    const bool was = timer_cancel(timer->alarm_id);
    timer->alarm_id = 0;
    return was;
}

// ---- NET: the Parrot Wi-Fi adapter (cvnet.h) ----------------------------------------
// The SDK's cvnet.c runs here as it does on the cart. The adapter's USB
// serial port (cvnet_pvt.h; cvusb_net.c on the cart) is a connection to a
// model of the adapter: PC_NET=PATH, the Unix socket that test/wifi's
// parrotwifi-model --socket PATH listens on (test/wifi/README.md). Without
// PC_NET, or for a plugin without NET, no adapter is plugged in. In the
// script, net=off unplugs it and net=on plugs it in again (a new
// connection, as a replug is a new USB device to the cart).
// The adapter's model works on this computer's clock, the console's model
// on its own: while cvnet.c waits for an answer, a read waits up to 50 ms
// (5 in the simulator) for one, and the console's clock moves on by as long
// as it waited, so the cart's time limits mean what they do on the cart.
#ifdef SIM_HOOKS
#define NET_WAIT_MS 5
#else
#define NET_WAIT_MS 50
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
static int net_fd = -1;
static uint32_t net_id, net_mounts;
static bool net_unplugged, net_said;
static bool net_bootsel;                // the plugin sent BOOTSEL: a hang-up now is the adapter restarting
static bool pico_restarted;             // the bootloader had the whole UF2: PC_NET_AFTER's adapter
static void pico_plug(const char *kind);

static void net_close(const char *why) {
    if (net_fd < 0) return;
    close(net_fd);
    net_fd = -1;
    net_id = 0;
    logline("net: %s", why);
}

#ifndef _WIN32
static uint64_t real_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}
#endif

static void net_plug(void) {
#ifndef _WIN32
    const char *path = getenv("PC_NET");
    if (pico_restarted && getenv("PC_NET_AFTER") && *getenv("PC_NET_AFTER")) path = getenv("PC_NET_AFTER");
    if (!CVUSB_NET || net_fd >= 0 || net_unplugged || !path || !*path) return;
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof a.sun_path) { fprintf(stderr, "PC_NET: %s is too long for a socket's path\n", path); exit(2); }
    strcpy(a.sun_path, path);
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        if (fd >= 0) close(fd);
        if (!net_said) logline("net: no adapter's model at PC_NET (%s)", path);
        net_said = true;
        return;
    }
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    net_fd = fd;
    net_id = ++net_mounts;
    logline("net: the Wi-Fi adapter is plugged in");
#endif
}

uint32_t cvnet_port_id(void) {
    net_plug();
    return net_id;
}

#ifndef _WIN32
// PC_REALTIME=1: the console's clock goes no faster than this computer's, for
// a test that acts from outside while the plugin waits on its own (a phone on
// the adapter's setup page, test/wifi). Without it the model runs as fast as
// it can, except while cvnet.c waits for an answer.
static void realtime(void) {
    static int on = -1;
    static uint64_t real0, model0;
    if (on < 0) {
        on = getenv("PC_REALTIME") && atoi(getenv("PC_REALTIME"));
        real0 = real_us();
        model0 = now_us;
    }
    if (!on) return;
    const uint64_t real = real_us() - real0, model = now_us - model0;
    if (model > real + 1000) usleep((useconds_t)(model - real));
}
#endif

int cvnet_port_read(uint8_t *buf, int max, bool waiting) {
#ifndef _WIN32
    realtime();
    for (int pass = 0; net_fd >= 0 && max > 0; pass++) {
        const ssize_t n = recv(net_fd, buf, (size_t)max, 0);
        if (n > 0) return (int)n;
        if (n == 0 && net_bootsel) {
            // BOOTSEL: the adapter restarts in its USB bootloader, and is that drive now
            net_close("the adapter restarted in its USB bootloader");
            net_bootsel = false;
            net_unplugged = true;       // (the model's socket would take the old adapter back)
            pico_plug("boot");
            return 0;
        }
        if (n == 0) { net_close("the adapter's model hung up: unplugged"); return 0; }
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { net_close("the adapter's connection failed: unplugged"); return 0; }
        if (!waiting || pass) return 0;
        struct pollfd p = {net_fd, POLLIN, 0};
        const uint64_t t0 = real_us();
        poll(&p, 1, NET_WAIT_MS);
        clock_to(now_us + (real_us() - t0));
    }
#else
    (void)buf, (void)max, (void)waiting;
#endif
    return 0;
}

uint32_t cvnet_port_room(void) { return net_fd >= 0 ? 4096 : 0; }

bool cvnet_port_write(const uint8_t *buf, uint32_t n) {
#ifndef _WIN32
    if (n == 15 && buf[0] == 0xA5 && buf[1] == 0x0B && buf[3] == 8 && !memcmp(buf + 5, "BOOTSEL!", 8)) net_bootsel = true;
    while (net_fd >= 0 && n) {
        const ssize_t k = send(net_fd, buf, n, MSG_NOSIGNAL);
        if (k > 0) { buf += k; n -= (uint32_t)k; continue; }
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            struct pollfd p = {net_fd, POLLOUT, 0};
            poll(&p, 1, 100);
            continue;
        }
        net_close("the adapter's connection failed: unplugged");
    }
    return net_fd >= 0;
#else
    (void)buf, (void)n;
    return false;
#endif
}

// ---- PICO_UF2: drives on the hub (cvpico.h) ----------------------------------------
// The SDK's cvpico.c runs here as on the cart. The drives (cvpico_pvt.h;
// cvusb_pico.c on the cart) are models:
//   PC_PICO=boot     a Pico 2 in its USB bootloader (2E8A:000F, a small FAT16
//                    whose INFO_UF2.TXT says RP2350) is on the hub from the
//                    start; wrong: a 2E8A:000F drive whose INFO_UF2.TXT
//                    doesn't say RP2350; rp2040: an older Pico's bootloader
//                    (2E8A:0003)
//   PC_STICK=1       a USB stick too (0781:5583). As on the cart (cvusb_pico.c's
//                    tuh_msc_claim_cb), only Raspberry Pi's bootloaders are set
//                    up as drives: the stick is left alone, never listed to
//                    cvpico.c, and counted as refused. A write to it fails the
//                    run; the log's last lines say how often it was read and
//                    written
//   pico=... stick=...   the script's words for the same, and off
// The bootloader takes a UF2 block written to any sector, as the RP2350's
// does, a millisecond a block. When it has every block of the image (their
// numBlocks), it restarts: the drive goes, PC_OUT/pico.uf2 holds what was
// written (every block, in the order it came), and the Wi-Fi adapter comes
// in its place: PC_NET_AFTER's model (a newer firmware, or the first one)
// if set, else PC_NET's. With NET, when the plugin has sent BOOTSEL (with
// its magic) and the adapter's model hangs up, the adapter has restarted in
// its bootloader: that drive comes by itself.
// The flash, as the bootloader writes it. An RP2350 A2's bootrom writes
// every block it's given, the SDK's RP2350-E10 absolute block too (A3 and
// later leave out a block marked RP2_IGNORE_BLOCK: PC_PICO_CHIP=A3). The
// address wraps to the Pico 2 W's 4 MB of flash (its chip ignores the
// higher address bits), so the E10 block's 0x10FFFF00 is 0x3FFF00. A block
// in the last 4 KB, where Parrot Wi-Fi keeps the saved network, erases it:
// when the Pico restarts, the log says so and PC_PICO_CREDS (the adapter's
// model's --creds file) is deleted, so the adapter that comes has no
// network saved.
enum { DRV_PICO, DRV_STICK, DRV_N };
static struct {
    bool in;
    uint32_t id;
    uint16_t vid, pid;
    const char *info;
    unsigned reads, writes;
    uint32_t got, need;                 // the image's blocks taken, of its numBlocks
    uint8_t seen[1024];                 // which (up to 8192 blocks)
} drv[DRV_N];
static uint32_t drv_mounts, drv_umounts, drv_refused;
static FILE *pico_out;
static bool pico_creds_hit;             // a block for the saved network's 4 KB came
static bool drv_taken(int d) { return drv[d].vid == 0x2E8A && (drv[d].pid == 0x000F || drv[d].pid == 0x0003); }
static struct { bool on; int d; bool write; uint32_t lba; uint8_t *buf; uint16_t count; uint64_t due; int8_t result; } xfer;
#define DRV_BLOCKS 262144u              // 128 MB, as the RP2350's bootloader says
#define FAT_ROOT (1 + 2 * 0x81)
#define FAT_DATA (FAT_ROOT + 32)

static void drv_out(int d, const char *why) {
    if (!drv[d].in) return;
    drv[d].in = false;
    if (drv_taken(d)) drv_umounts++;
    if (xfer.on && xfer.d == d) xfer.on = false, xfer.result = -1;
    if (d == DRV_PICO && pico_out) { fclose(pico_out); pico_out = NULL; }
    logline("pico: %s", why);
}

static void pico_plug(const char *kind) {
    drv_out(DRV_PICO, "the Pico was pulled out");
    if (!strcmp(kind, "off")) return;
    const bool boot = !strcmp(kind, "boot"), rp2040 = !strcmp(kind, "rp2040");
    if (!boot && !rp2040 && strcmp(kind, "wrong")) { fprintf(stderr, "PC_PICO / pico=%s? It's boot, wrong, rp2040 or off\n", kind); exit(2); }
    memset(&drv[DRV_PICO], 0, sizeof drv[DRV_PICO]);
    pico_creds_hit = false;
    drv[DRV_PICO].in = true;
    drv[DRV_PICO].id = ++drv_mounts;
    drv[DRV_PICO].vid = 0x2E8A;
    drv[DRV_PICO].pid = rp2040 ? 0x0003 : 0x000F;
    drv[DRV_PICO].info = boot ? "UF2 Bootloader v1.0\r\nModel: Raspberry Pi RP2350\r\nBoard-ID: RP2350\r\n"
                         : rp2040 ? "UF2 Bootloader v3.0\r\nModel: Raspberry Pi RP2\r\nBoard-ID: RPI-RP2\r\n"
                                  : "UF2 Bootloader v1.0\r\nModel: Some Other Board\r\n";
    logline("pico: %s plugged in", boot ? "a Pico 2 in its USB bootloader" : rp2040 ? "an RP2040 Pico in its USB bootloader"
                                                                                  : "a drive 2E8A:000F that isn't a Pico 2");
}

static void stick_plug(bool in) {
    if (!in) { drv_out(DRV_STICK, "the USB stick was pulled out"); return; }
    if (drv[DRV_STICK].in) return;
    const unsigned r = drv[DRV_STICK].reads, w = drv[DRV_STICK].writes;
    memset(&drv[DRV_STICK], 0, sizeof drv[DRV_STICK]);
    drv[DRV_STICK].in = true;
    drv[DRV_STICK].id = ++drv_mounts;
    drv[DRV_STICK].vid = 0x0781;
    drv[DRV_STICK].pid = 0x5583;
    drv[DRV_STICK].info = "";
    drv[DRV_STICK].reads = r;
    drv[DRV_STICK].writes = w;
    drv_refused++;
    logline("pico: a USB stick plugged in (left alone: not a Raspberry Pi bootloader)");
}

static void drives_start(void) {
    static bool done;
    if (done) return;
    done = true;
    if (!CVUSB_PICO_UF2) return;
    if (getenv("PC_PICO") && *getenv("PC_PICO")) pico_plug(getenv("PC_PICO"));
    if (getenv("PC_STICK") && atoi(getenv("PC_STICK"))) stick_plug(true);
}

static void put16le(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v, b[1] = (uint8_t)(v >> 8); }
static void put32le(uint8_t *b, uint32_t v) { put16le(b, (uint16_t)v), put16le(b + 2, (uint16_t)(v >> 16)); }
static uint32_t get32le(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

// the bootloader's FAT16 (1 reserved sector, 2 FATs of 0x81, 512 root entries, 8 sectors a cluster)
static void fat_sector(int d, uint32_t lba, uint8_t *b) {
    memset(b, 0, 512);
    if (d != DRV_PICO) return;          // (a stick's sectors: zeros)
    if (lba == 0) {
        b[0] = 0xEB, b[1] = 0x3C, b[2] = 0x90;
        memcpy(b + 3, "UF2 UF2 ", 8);
        put16le(b + 11, 512), b[13] = 8, put16le(b + 14, 1), b[16] = 2, put16le(b + 17, 512);
        b[21] = 0xF8, put16le(b + 22, 0x81), put32le(b + 32, DRV_BLOCKS);
        b[510] = 0x55, b[511] = 0xAA;
    } else if (lba == FAT_ROOT) {
        memcpy(b, "RP2350     ", 11), b[11] = 0x08;
        memcpy(b + 32, "INDEX   HTM", 11), b[43] = 0x01, put16le(b + 58, 2), put32le(b + 60, 160);
        memcpy(b + 64, "INFO_UF2TXT", 11), b[75] = 0x01, put16le(b + 90, 3), put32le(b + 92, (uint32_t)strlen(drv[d].info));
    } else if (lba == FAT_DATA + 8) {
        memcpy(b, drv[d].info, strlen(drv[d].info));
    }
}

static void pico_take(const uint8_t *b) {
    if (!pico_out) {
        char path[1024];
        snprintf(path, sizeof path, "%s/pico.uf2", out_dir);
        pico_out = fopen(path, "wb");
    }
    if (pico_out) fwrite(b, 1, 512, pico_out);
    if (get32le(b) != 0x0A324655u || get32le(b + 4) != 0x9E5D5157u || get32le(b + 508) != 0x0AB16F30u) return;
    const uint32_t flags = get32le(b + 8), addr = get32le(b + 12), size = get32le(b + 16);
    const bool ignored = (flags & 0x8000) && size <= 472 && get32le(b + 32 + size) == 0x9957E304u;
    const char *chip = getenv("PC_PICO_CHIP");
    if (!(flags & 1) && size && !(ignored && chip && !strcmp(chip, "A3"))) {
        const uint32_t from = (addr - 0x10000000u) & 0x3FFFFFu, to = (addr + size - 1 - 0x10000000u) & 0x3FFFFFu;
        if ((from >= 0x3FF000u || to >= 0x3FF000u) && !pico_creds_hit) {
            logline("pico: a block for 0x%08X: the bootloader erases flash 0x3FF000-0x3FFFFF, the saved network", addr);
            pico_creds_hit = true;
        }
    }
    if (get32le(b + 28) == 0xE48BFF57u) return;         // the absolute block (RP2350-E10): its own "file"
    const uint32_t no = get32le(b + 20), of = get32le(b + 24);
    if (!of || no >= of || no >= 8 * sizeof drv[0].seen) return;
    drv[DRV_PICO].need = of;
    if (!(drv[DRV_PICO].seen[no / 8] & (1u << (no % 8)))) {
        drv[DRV_PICO].seen[no / 8] |= (uint8_t)(1u << (no % 8));
        drv[DRV_PICO].got++;
    }
}

int cvpico_port_list(cvpico_dev_t *devs, int max) {
    drives_start();
    int k = 0;
    for (int d = 0; d < DRV_N && k < max; d++)
        if (drv[d].in && drv_taken(d)) devs[k++] = (cvpico_dev_t){drv[d].id, drv[d].vid, drv[d].pid, DRV_BLOCKS};
    return k;
}

// the diagnostic page's list: a hub (9) with the drives on ports 1 and 2 and the adapter on 3
int cvpico_usb_list(cvpico_usbdev_t *d, int max, cvpico_usbinfo_t *info) {
    drives_start();
    int k = 0;
    if (k < max) d[k++] = (cvpico_usbdev_t){9, 0, 0, 1, 0x05E3, 0x0610};
    for (int i = 0; i < DRV_N && k < max; i++)
        if (drv[i].in) d[k++] = (cvpico_usbdev_t){(uint8_t)(1 + i), 9, (uint8_t)(1 + i), 1, drv[i].vid, drv[i].pid};
    if (net_id && k < max) d[k++] = (cvpico_usbdev_t){3, 9, 3, 1, 0x2E8A, 0x10FF};
    if (info) *info = (cvpico_usbinfo_t){drv_mounts - drv_refused, drv_umounts, drv_refused,
                                         drv_refused ? 0x0781 : 0, drv_refused ? 0x5583 : 0};
    return k;
}

static bool drv_ask(bool write, uint32_t id, uint32_t lba, const uint8_t *buf, uint16_t count) {
    if (xfer.on || !count || count > 8) return false;
    for (int d = 0; d < DRV_N; d++) {
        if (!drv[d].in || drv[d].id != id) continue;
        if (lba + count > DRV_BLOCKS) return false;
        if (write && (drv[d].vid != 0x2E8A || drv[d].pid != 0x000F)) {     // as cvusb_pico.c refuses it
            logline("pico: a write to %04X:%04X refused", drv[d].vid, drv[d].pid);
            return false;
        }
        xfer.on = true, xfer.d = d, xfer.write = write, xfer.lba = lba, xfer.buf = (uint8_t *)buf, xfer.count = count;
        xfer.due = now_us + (write ? 1000u * count : 1000u);
        xfer.result = 0;
        return true;
    }
    return false;
}
bool cvpico_port_read(uint32_t id, uint32_t lba, uint8_t *buf, uint16_t count) { return drv_ask(false, id, lba, buf, count); }
bool cvpico_port_write(uint32_t id, uint32_t lba, const uint8_t *buf, uint16_t count) { return drv_ask(true, id, lba, buf, count); }

int cvpico_port_done(void) {
    if (!xfer.on) return xfer.result;
    if (now_us < xfer.due) return 0;
    const int d = xfer.d;
    xfer.on = false;
    if (!drv[d].in) return xfer.result = -1;
    if (xfer.write) {
        drv[d].writes++;
        if (d == DRV_STICK) fail("something wrote to the USB stick");
        for (int i = 0; i < xfer.count; i++) pico_take(xfer.buf + 512 * i);
        if (d == DRV_PICO && drv[d].need && drv[d].got == drv[d].need) {
            logline("pico: the bootloader has all %u blocks of the image: it restarts", (unsigned)drv[d].need);
            if (pico_creds_hit) {
                const char *creds = getenv("PC_PICO_CREDS");
                logline("pico: the adapter's saved network was erased%s", creds && *creds ? " (PC_PICO_CREDS deleted)" : "");
                if (creds && *creds) unlink(creds);
                pico_creds_hit = false;
            }
            drv_out(DRV_PICO, "the Pico left its bootloader");
            pico_restarted = true;
            net_unplugged = false;
            net_said = false;
            if (net_fd >= 0) net_close("unplugged (the Pico's restart)");
        }
    } else {
        drv[d].reads++;
        for (int i = 0; i < xfer.count; i++) fat_sector(d, xfer.lba + (uint32_t)i, xfer.buf + 512 * i);
    }
    return xfer.result = 1;
}

// ---- the inputs ------------------------------------------------------------------
static uint8_t joy_held;        // wired.h's WIRED_* order: up right down left fire fire2
static int key_held = -1;
static uint8_t joy2_held;       // controller 2's, the same way
static int key2_held = -1;
static bool pad_in[CVUSB_PAD_MAX];      // USB pads 1 and 2
static gamepad_t pad_state[CVUSB_PAD_MAX];
static const char *pad_kind[CVUSB_PAD_MAX] = {"SWITCH PRO", "SWITCH PRO"};
static bool computer = true, computer_asks;
static uint8_t kb_down[6], kb_mods;
static void usb_key(uint8_t usage, bool down);
static void usb_key_report(void);
static void usb_mouse(int dx, int dy, uint8_t buttons, int wheel);
static void usb_midi_in(const char *hex);
static struct { uint8_t usage; bool down; } kq[64];
static int kq_n, kq_at, kb_count;
static int mouse_dx, mouse_dy, mouse_seen;
static uint8_t mouse_btn;
static char *script;
static const char *script_at;
static void snapshot(const char *name);

static uint32_t names(const char *v, const char *const *tab, int n) {
    uint32_t bits = 0;
    char buf[128];
    strncpy(buf, v, sizeof buf - 1);
    buf[sizeof buf - 1] = 0;
    for (char *w = strtok(buf, "+"); w; w = strtok(NULL, "+")) {
        int i = 0;
        while (i < n && strcmp(w, tab[i])) i++;
        if (i == n) { fprintf(stderr, "PC_SCRIPT: what is \"%s\"?\n", w); exit(2); }
        bits |= 1u << i;
    }
    return bits;
}

// key=5: the keypad key held (0-9, 10 for *, 11 for #), or -1 for none
static int keypad_key(const char *what, const char *v) {
    if (!*v) return -1;
    if (!v[1] && *v >= '0' && *v <= '9') return *v - '0';
    if (!strcmp(v, "*")) return 10;
    if (!strcmp(v, "#")) return 11;
    fprintf(stderr, "PC_SCRIPT: %s=%s? A keypad key is 0 to 9, * or #, and %s= lets go\n", what, v, what);
    exit(2);
}

// type=TEXT: the keys of a US keyboard, a step at a time from script_step()
static char type_buf[512];              // what's left to type, escapes undone
static size_t type_n, type_at;
static bool type_up;                    // the key is down: let it go next
static uint64_t type_next;              // when the next step is due
static unsigned type_ms = 50;           // a key's time (typems=)

// a character's HID usage on a US keyboard, and whether it needs Shift
static bool us_key(char c, uint8_t *usage, bool *shift) {
    static const char plain[] = "1234567890\n\x1b\b\t -=[]\\#;'`,./";      // from 1E
    static const char shifted[] = "!@#$%^&*()\n\x1b\b\t _+{}|~:\"~<>?";
    *shift = false;
    if (c >= 'a' && c <= 'z') { *usage = (uint8_t)(0x04 + c - 'a'); return true; }
    if (c >= 'A' && c <= 'Z') { *usage = (uint8_t)(0x04 + c - 'A'); *shift = true; return true; }
    for (int i = 0; plain[i]; i++) {
        if (i == 0x32 - 0x1E) continue;     // (0x32, the non-US # key: not on a US keyboard)
        if (c == plain[i]) { *usage = (uint8_t)(0x1E + i); return true; }
        if (c == shifted[i] && i < 10) { *usage = (uint8_t)(0x1E + i); *shift = true; return true; }
        if (c == shifted[i] && i > 14) { *usage = (uint8_t)(0x1E + i); *shift = true; return true; }
    }
    return false;
}

static void type_text(const char *v) {
    if (type_at < type_n) { fprintf(stderr, "PC_SCRIPT: type=%s while type= is still typing\n", v); exit(2); }
    type_n = type_at = 0;
    for (const char *p = v; *p && type_n < sizeof type_buf; p++) {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            c = *p == 's' ? ' ' : *p == 'r' || *p == 'n' ? '\n' : *p == 't' ? '\t' : *p == 'b' ? '\b' : *p == 'e' ? '\x1b' : *p;
        }
        uint8_t u;
        bool sh;
        if (!us_key(c, &u, &sh)) {
            if (c > ' ' && c < 127) fprintf(stderr, "PC_SCRIPT: type= can't type \"%c\" on a US keyboard\n", c);
            else fprintf(stderr, "PC_SCRIPT: type= can't type the byte %02X on a US keyboard (\\s is a space)\n", (unsigned char)c);
            exit(2);
        }
        type_buf[type_n++] = c;
    }
    type_up = false;
    type_next = now_us;
}

// the typing's steps due by then: a key down (with Shift if it needs it),
// then up half a key's time later
static void type_step(uint64_t by) {
    while (type_at < type_n && type_next <= by) {
        uint8_t u;
        bool sh;
        us_key(type_buf[type_at], &u, &sh);
        if (!type_up) {
            if (sh) usb_key(0xE1, true);
            usb_key(u, true);
            type_next += (uint64_t)type_ms * 500;
        } else {
            usb_key(u, false);
            if (sh) usb_key(0xE1, false);
            type_at++;
            type_next += (uint64_t)type_ms * 500;
        }
        type_up = !type_up;
    }
}

// "pad", "pad2" ...: which USB pad an event is about (0 or 1), or -1 if it isn't BASE's
static int pad_of(const char *what, const char *base, const char *tail) {
    const size_t n = strlen(base);
    if (strncmp(what, base, n)) return -1;
    const int k = what[n] == '2' ? 1 : 0;
    return !strcmp(what + n + k, tail) ? k : -1;
}

static void event(const char *what, const char *v) {
    static const char *const joy[] = {"up", "right", "down", "left", "fire", "fire2"};
    static const char *const pad[] = {"up", "down", "left", "right", "south", "east", "west", "north", "l", "r",
                                      "zl", "zr", "minus", "plus", "home", "capture", "ls", "rs"};
    int a = 0, b = 0, c = 0, k;
    logline("script %s=%s", what, v);
    if (!strcmp(what, "joy")) joy_held = (uint8_t)names(v, joy, 6);
    else if (!strcmp(what, "key")) key_held = keypad_key(what, v);
    else if (!strcmp(what, "joy2")) joy2_held = (uint8_t)names(v, joy, 6);
    else if (!strcmp(what, "key2")) key2_held = keypad_key(what, v);
    else if ((k = pad_of(what, "pad", "")) >= 0) {
        pad_in[k] = strcmp(v, "off") != 0;
        if (pad_in[k]) pad_state[k].buttons = names(v, pad, 18);
        else memset(&pad_state[k], 0, sizeof pad_state[k]);
    } else if ((k = pad_of(what, "lstick", "")) >= 0 && sscanf(v, "%d,%d", &a, &b) == 2) { pad_state[k].lx = (int16_t)a; pad_state[k].ly = (int16_t)b; }
    else if ((k = pad_of(what, "rstick", "")) >= 0 && sscanf(v, "%d,%d", &a, &b) == 2) { pad_state[k].rx = (int16_t)a; pad_state[k].ry = (int16_t)b; }
    else if ((k = pad_of(what, "pad", "kind")) >= 0) {   // as the cart names them (cvusb_pad_kind)
        static const char *const kinds[][2] = {{"switch", "SWITCH PRO"}, {"hid", "HID PAD"}, {"xbox360", "XBOX 360"},
                                               {"xbox360w", "XBOX 360 WIRELESS"}, {"xboxone", "XBOX ONE"},
                                               {"xbox", "XBOX"}};
        size_t j = 0;
        while (j < sizeof kinds / sizeof kinds[0] && strcmp(v, kinds[j][0])) j++;
        if (j == sizeof kinds / sizeof kinds[0]) {
            fprintf(stderr, "PC_SCRIPT: %s=%s? It's switch, hid, xbox360, xbox360w, xboxone or xbox\n", what, v);
            exit(2);
        }
        pad_kind[k] = kinds[j][1];
    }
    else if (!strcmp(what, "keydown") || !strcmp(what, "keyup")) usb_key((uint8_t)strtol(v, NULL, 16), what[3] == 'd');
    else if (!strcmp(what, "type")) type_text(v);
    else if (!strcmp(what, "typems")) {
        if (atoi(v) < 2) { fprintf(stderr, "PC_SCRIPT: typems=%s? A key's time is 2 ms or more\n", v); exit(2); }
        type_ms = (unsigned)atoi(v);
    }
    else if (!strcmp(what, "mods")) {
        kb_count = 1;
        kb_mods = (uint8_t)strtol(v, NULL, 16);
        usb_key_report();
    } else if (!strcmp(what, "mouse") && sscanf(v, "%d,%d,%d", &a, &b, &c) == 3) {
        int w = 0;
        if (sscanf(v, "%*d,%*d,%*d,%d", &w) != 1) w = 0;
        usb_mouse(a, b, (uint8_t)c, w);
    } else if (!strcmp(what, "midiin")) usb_midi_in(v);
    else if (!strcmp(what, "computer")) { computer_asks = !strcmp(v, "ask"); computer = !computer_asks && atoi(v) != 0; }
    else if (!strcmp(what, "snap")) snapshot(v);
    else if (!strcmp(what, "net") && (!strcmp(v, "off") || !strcmp(v, "on"))) {
        if (!CVUSB_NET) { fprintf(stderr, "PC_SCRIPT: net=%s, but the plugin has no NET (cvcart_features)\n", v); exit(2); }
        net_unplugged = !strcmp(v, "off");
        if (net_unplugged) net_close("unplugged (the script)");
    }
    else if (!strcmp(what, "pico") || !strcmp(what, "stick")) {
        if (!CVUSB_PICO_UF2) { fprintf(stderr, "PC_SCRIPT: %s=%s, but the plugin has no PICO_UF2 (cvcart_features)\n", what, v); exit(2); }
        drives_start();
        if (what[0] == 'p') pico_plug(v);
        else stick_plug(!strcmp(v, "on"));
    }
    else if (SIM_EVENT(what, v)) {}
    else { fprintf(stderr, "PC_SCRIPT: what is \"%s=%s\"?\n", what, v); exit(2); }
}

// the script's words due by then: console_step() runs them at each frame's
// start, and between frames at each SDK call, so a USB or MIDI word lands
// at its own millisecond (as near as the plugin's calls come), not on the
// next frame. The console reads its controllers once a frame either way.
static void script_words(uint64_t by) {
    static unsigned last_ms;
    while (script_at && *script_at) {
        char what[32], v[512] = "";
        unsigned ms;
        int used = 0;
        if (sscanf(script_at, " %u:%31[a-z0-9]=%n", &ms, what, &used) < 2 || !used) { fprintf(stderr, "PC_SCRIPT: can't read \"%s\"\n", script_at); exit(2); }
        if (ms < last_ms) {
            fprintf(stderr, "PC_SCRIPT: %u:%s= comes after a word at %u ms. Put the words in time order\n", ms, what, last_ms);
            exit(2);
        }
        last_ms = ms;
        if ((uint64_t)ms * 1000 > by) return;
        script_at += used;
        int n = 0;
        while (script_at[n] && !isspace((unsigned char)script_at[n]) && n < (int)sizeof v - 1) n++;
        memcpy(v, script_at, (size_t)n);
        v[n] = 0;
        script_at += n;
        while (isspace((unsigned char)*script_at)) script_at++;
        event(what, v);
    }
}

static void script_step(uint64_t by) {
    type_step(by);
    script_words(by);
    type_step(by);
}

// ---- PNGs ------------------------------------------------------------------------
static void put32(FILE *f, uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; fwrite(b, 1, 4, f); }

static void chunk(FILE *f, const char *type, const uint8_t *d, uint32_t n) {
    put32(f, n);
    uint32_t crc = (uint32_t)crc32(0, (const uint8_t *)type, 4);
    fwrite(type, 1, 4, f);
    if (n) { fwrite(d, 1, n, f); crc = (uint32_t)crc32(crc, d, n); }
    put32(f, crc);
}

// 256x192, 16 colours: the console's picture, a pixel a pixel
static void png(const char *name, uint8_t pic[VDP_H][VDP_W]) {
    static uint8_t raw[VDP_H * (1 + VDP_W)], z[sizeof raw + 1024];
    for (int y = 0; y < VDP_H; y++) {
        raw[y * (1 + VDP_W)] = 0;
        memcpy(raw + y * (1 + VDP_W) + 1, pic[y], VDP_W);
    }
    uLongf zn = sizeof z;
    compress2(z, &zn, raw, sizeof raw, 9);
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.png", out_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    const uint8_t ihdr[13] = {0, 0, VDP_W >> 8, VDP_W & 255, 0, 0, 0, VDP_H, 8, 3};   // 8 bits, a palette
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "PLTE", &vdp_rgb[0][0], 48);
    chunk(f, "IDAT", z, (uint32_t)zn);
    chunk(f, "IEND", 0, 0);
    fclose(f);
}

// ---- the screen kernel (cvkernel.h; midihello.asm) -------------------------------
static bool k_on, f_on;                 // which kernel the plugin started
static uint8_t k_vram[VRAM_SIZE];       // the console's VRAM
static uint8_t k_reg[8] = {0x02, 0xE0, 0x0E, 0xFF, 0x03, 0x76, 0x03, 0x01};   // its registers, as midihello.asm sets them
static bool k_hello = true;             // it has run no list yet
static uint8_t k_done;                  // the last list it ran, or took as done
static struct { bool out, full; uint8_t seq; size_t n; uint8_t bytes[LIST_SIZE]; } k_list;
static struct { int kind; uint8_t bits; } k_rep[16];
static int k_rep_n;
static uint64_t next_frame = FRAME_US;
static char note[33];
static uint8_t mbox[MB_SIZE], mbox_live[MB_SIZE];
static cvs_t *cvs_seen;
static uint32_t lists_sent, sounds_sent;

// lists.bin, for tools/mame-replay.sh: each list after 9 bytes: its kernel
// ('K' or 'F'), full (for 'F': 1 when the kernel reads controller 2), seq,
// its length, the ms it was sent at (3 bytes), and flags (1: a frame list
// meant to run back to back, which the next must follow without a wait)
static void list_record(char kernel, bool full, uint8_t seq, const uint8_t *b, size_t n, uint8_t flags) {
    const uint8_t h[9] = {(uint8_t)kernel, full, seq, (uint8_t)n, (uint8_t)(n >> 8),
                          (uint8_t)(now_us / 1000), (uint8_t)(now_us / 1000 >> 8), (uint8_t)(now_us / 1000 >> 16), flags};
    fwrite(h, 1, 9, listf);
    fwrite(b, 1, n, listf);
    lists_sent++;
}

// sound.bin, the screen kernel's sound for tools/mame-replay.sh and
// tools/listlevel.py: "PCSOUND1", then each time the plugin publishes a
// change to the mailbox's sound, the us since cvk_start() (4 bytes, little
// end first) and the mailbox's first 13 bytes as published (SND_SEQ, the 10
// sound bytes, NSEQ, NCTL). The last record, at the end, repeats the one
// before it.
static uint64_t k_start_us;
static void sound_record(void) {
    if (!soundf) return;
    const uint32_t us = (uint32_t)(now_us - k_start_us);
    const uint8_t t[4] = {(uint8_t)us, (uint8_t)(us >> 8), (uint8_t)(us >> 16), (uint8_t)(us >> 24)};
    fwrite(t, 1, 4, soundf);
    fwrite(mbox, 1, MB_NCTL + 1, soundf);
}

static void k_frame(void) {
    if (k_list.out) {                   // LIST_SEQ changed: run it, or (just started, and it isn't a whole screen) skip it
        if (!k_hello || k_list.full) {
            if (!vdp_run(k_vram, k_reg, k_list.bytes, k_list.n)) fail("the console can't run list %u: it is malformed", k_list.seq);
            k_hello = false;
        }
        k_done = k_list.seq;
        k_list.out = false;
    }
    static const uint8_t lines[12] = {10, 13, 7, 12, 2, 3, 14, 5, 1, 11, 9, 6};   // wired.h's table, the other way
    k_rep_n = 0;
    k_rep[k_rep_n].kind = REPORT_KIND_JOY;
    k_rep[k_rep_n++].bits = (uint8_t)(~joy_held & 0x1F);
    k_rep[k_rep_n].kind = REPORT_KIND_KEY;
    k_rep[k_rep_n++].bits = (uint8_t)((key_held < 0 ? 15 : lines[key_held]) | (joy_held & 32 ? 0 : 0x10));
    k_rep[k_rep_n].kind = k_hello ? REPORT_KIND_HELLO : REPORT_KIND_ACK;
    k_rep[k_rep_n++].bits = k_done & 31;
}

void cvk_start(const cvk_config_t *c) {
    (void)c;
    k_on = true;
    t_task = now_us;
    k_start_us = now_us;
    char path[1024];
    snprintf(path, sizeof path, "%s/sound.bin", out_dir);
    if (SIM_SOUND_FILE() && (soundf = fopen(path, "wb"))) fwrite("PCSOUND1", 1, 8, soundf);
    vdp_t v;
    vdp_init(&v);
    memcpy(k_vram, v.vram, VRAM_SIZE);
    memcpy(mbox + MB_SND, cvk_silence, MB_SND_LEN);
    memcpy(mbox_live, mbox, MB_SIZE);
}

const uint8_t cvk_silence[10] = {0x80, 0x00, 0x9F, 0xA0, 0x00, 0xBF, 0xC0, 0x00, 0xDF, 0xFF};
// On the cart cvk_task()/cvf_task() turn the data bus on once the console is
// seen, and take RESET back to the menu. Here the console runs from any SDK
// call, so a loop that polls the console without them (a title screen
// waiting for fire) works on the Mac and shows black or garbage on a
// console. One blocking step, like starting the card, doesn't poll and is
// fine; polling for more than 100 ms without the task call is the bug.
static bool leaving;                    // the exit function runs: core 1 has stopped, the console calls do nothing
static void polled(const char *task) {
    if (leaving || task_failed || now_us - t_task <= 100000) return;
    task_failed = true;
    fail("the plugin polled the console for %u ms without calling %s: on a real console the screen stays "
         "black or garbage and RESET can't get back to the menu. Call it on every pass of every loop, title "
         "screens and waits too", (unsigned)((now_us - t_task) / 1000), task);
}

void cvk_task(uint32_t t) { (void)t; t_task = now_us; console_step(); }
void cvk_home(bool on) { home_off = !on; logline("cvk_home(%s)", on ? "true" : "false"); }
void cvk_note(const char *s) { memset(note, 0, sizeof note); if (s) strncpy(note, s, 32); logline("note \"%s\"", note); }
bool cvk_console_on(void) { return true; }

bool cvk_report(uint32_t t, int *kind, uint8_t *bits) {
    (void)t;
    if (leaving) return false;
    polled("cvk_task()");
    console_step();
    if (!k_rep_n) return false;
    *kind = k_rep[0].kind;
    *bits = k_rep[0].bits;
    memmove(k_rep, k_rep + 1, sizeof k_rep[0] * (size_t)--k_rep_n);
    return true;
}

void cvk_mb(unsigned i, uint8_t v) { if (i < MB_SIZE) mbox[i] = v; }

void cvk_publish(void) {
    if (mbox[MB_NSEQ] != mbox_live[MB_NSEQ]) logline("noise control %02X (%s noise, rate %u)", mbox[MB_NCTL], mbox[MB_NCTL] & 4 ? "white" : "periodic", mbox[MB_NCTL] & 3);
    if (mbox[MB_SND_SEQ] != mbox_live[MB_SND_SEQ]) {
        const uint8_t *s = mbox + MB_SND;
        char line[128];
        int o = 0;
        for (int ch = 0; ch < 3; ch++) {
            const unsigned n = (s[3 * ch] & 15u) | (s[3 * ch + 1] & 63u) << 4, att = s[3 * ch + 2] & 15u;
            if (att == 15) o += snprintf(line + o, sizeof line - (size_t)o, " -");
            else o += snprintf(line + o, sizeof line - (size_t)o, " %.0fHz@%u", n ? 3579545.0 / (32.0 * n) : 0.0, att);
        }
        logline("sound%s noise@%u", line, s[9] & 15u);
        sounds_sent++;
    }
    if (mbox[MB_SND_SEQ] != mbox_live[MB_SND_SEQ] || mbox[MB_NSEQ] != mbox_live[MB_NSEQ]) sound_record();
    SIM_MAILBOX();
    memcpy(mbox_live, mbox, MB_SIZE);
}

void cvk_sound(const uint8_t snd[10]) {
    memcpy(mbox + MB_SND, snd, MB_SND_LEN);
    mbox[MB_SND_SEQ]++;
    cvk_publish();
}

void cvk_list(const uint8_t *list, size_t n, bool full, uint8_t seq) {
    if (k_list.out) fail("list %u sent before the console had run list %u (send one only when cvs_update() returns it)", seq, k_list.seq);
    if (n > LIST_SIZE) { fail("a list of %zu bytes: the console has room for %d", n, LIST_SIZE); n = LIST_SIZE; }
    memcpy(k_list.bytes, list, n);
    k_list.n = n;
    k_list.full = full;
    k_list.seq = seq;
    k_list.out = true;
    list_record('K', full, seq, list, n, 0);
}

// the SDK's own cvs_update (test/run.sh renames it), watched
#define CLASH_SHOWN 5
static unsigned clash_updates, clash_runs;
size_t sdk_cvs_update(cvs_t *s, cvs_draw_fn draw, void *ctx, uint8_t *list, size_t max, uint32_t now);
size_t cvs_update(cvs_t *s, cvs_draw_fn draw, void *ctx, uint8_t *list, size_t max, uint32_t now) {
    cvs_seen = s;
    const uint32_t bad = s->full ? 0 : s->vdp.bad_segments;
    const size_t n = sdk_cvs_update(s, draw, ctx, list, max, now);
    if (s->vdp.bad_segments > bad) {
        // (the first few in full; a game drawn in lines can clash every frame,
        // so the rest are counted, in one line at the end)
        clash_updates++;
        clash_runs += s->vdp.bad_segments - bad;
        if (clash_updates <= CLASH_SHOWN)
            fail("%u 8-pixel runs were drawn with three colours or more: the console shows two", s->vdp.bad_segments - bad);
        else
            fails++;
    }
    return n;
}

// ---- the frame kernel (cvframes.h; gbkernel.asm) ---------------------------------
#define VBLANK_T (70 * 228)
#define FRAME_T  (262 * 228)
#ifdef CVF_CTRL2
#define START_T  660                    // the list starts ~660 T after the NMI: 179 more, for controller 2
#define NOWAIT_T 533                    // MAME: a list's end to the next one's first command, not waiting (354 + 179)
#else
#define START_T  480                    // the list starts ~480 T after the NMI
#define NOWAIT_T 354                    // MAME: a list's end to the next one's first command, not waiting
#endif
#define NMI_T    105                    // MAME: the kernel's NMI, the BIOS's jump to it included
#define LIST_LIMIT (FRAME_T - 1200)     // a list that isn't back to back ends this early
static uint8_t f_vram[0x4000], f_reg[8] = {0x02, 0xE0, 0x06, 0xFF, 0x03, 0x36, 0x07, 0x01};
static struct { bool waiting; size_t n; uint8_t bytes[CVF_LIST_MAX]; } f_list;
static uint32_t f_frames, f_taken, f_worst_vb, f_worst_all, f_psg_bytes;
static void (*f_exit)(void), (*k_exit)(void);

// Back to back (porting.md, "The sound"): a plugin that plays samples makes
// every list a little longer than a frame, and the console goes from one
// list straight into the next, so a list's length is the sample clock. It
// says so with parrotcart_frames(TARGET BACK_TO_BACK) (plugin.cmake reads it:
// CVF_BACK_TO_BACK) or PC_BACK_TO_BACK=1. Then a list past LIST_LIMIT by
// gbkernel.asm's costs is a back-to-back list, and instead of failing it:
//   - its whole length by MAME's costs (a PSG byte 51 T, not 52; NOWAIT_T
//     and NMI_T as MAME runs them) must be over a frame, or the console
//     waits for the next frame after it: a gap in the sound. The header's
//     costs run a little over MAME's, so a list sized by them can fall short
//   - a list that starts right after one that ran into the next frame
//     isn't in the vertical blank, so its blank part must have no video
//     RAM writes (23 T a byte, too fast outside the blank)
// The model keeps the console's own clock: a list starts at the NMI, or at
// the end of one that ran past it; cvf_frames() counts the starts, as the
// cart does; and when no new list is ready the last one runs again.
static bool f_b2b;                      // the plugin's lists may run back to back
static uint64_t f_ticks;                // TV frames (NMIs) so far, for the console's clock
static int64_t f_next = -1;             // T of the next list's first command, or -1: after the next NMI
static uint32_t f_b2b_lists, f_b2b_min = UINT32_MAX, f_b2b_max, f_reruns;
static uint32_t f_reruns_long;          // of them, lists longer than a frame: samples played twice
static bool f_ran;                      // a list has run (one to run again)
static struct { size_t n; uint8_t bytes[CVF_LIST_MAX]; } f_last;

// a list's costs: kit, by gbkernel.asm's header from START_T (its end);
// vb, the same at its blank part's end; real, its commands by MAME's costs;
// vb_vram, video RAM bytes in its blank part. False if it's malformed
// (fail() says why, if loud).
typedef struct { uint32_t kit, vb, real, vb_vram; } f_cost_t;
static bool f_cost(const uint8_t *s, size_t n, f_cost_t *c, bool loud) {
    size_t i = 0;
    bool vblank = true;
    *c = (f_cost_t){START_T, 0, 0, 0};
    for (;;) {
        if (i >= n) { if (loud) fail("a frame list without its two ends"); return false; }
        const uint8_t op = s[i];
        if (op == 1) {
            if (i + 4 > n || i + 4 + s[i + 3] > n || !s[i + 3]) { if (loud) fail("a VRAM run past the list's end, or of 0 bytes"); return false; }
            const uint32_t k = 106 + (vblank ? 23u : 31u) * s[i + 3];
            c->kit += k;
            c->real += k;
            if (vblank) c->vb_vram += s[i + 3];
            i += 4u + s[i + 3];
        } else if (op == 2) {
            if (i + 2 + s[i + 1] > n) { if (loud) fail("PSG bytes past the list's end"); return false; }
            c->kit += 75 + 52u * s[i + 1];
            c->real += 75 + 51u * s[i + 1];
            i += 2u + s[i + 1];
        } else if (op == 3 && vblank) {
            c->kit += 114;
            c->real += 114;
            i += 3;
        } else if (op == 0) {
            if (vblank) { vblank = false; c->kit += 54; c->real += 54; c->vb = c->kit; i++; }
            else { c->kit += 52; c->real += 52; return true; }
        } else { if (loud) fail("a frame list's command %u at byte %zu", op, i); return false; }
    }
}

// a back-to-back list: by its costs, in back-to-back mode
static bool f_is_b2b(const f_cost_t *c) { return f_b2b && c->kit > LIST_LIMIT; }

// run a list: its writes into the model's VRAM and registers, its sound to
// the simulator (t0: T from this TV frame's NMI to its first command, and
// real: by MAME's costs, back to back), and the checks. in_blank: it
// started at an NMI, not straight after the list before
static void f_run(const uint8_t *s, size_t n, uint32_t t0, bool real, bool in_blank) {
    f_cost_t c;
    if (!f_cost(s, n, &c, true)) return;
    size_t i = 0;
    uint32_t t = t0;
    bool vblank = true;
    for (;;) {
        const uint8_t op = s[i];
        if (op == 1) {
            uint16_t a = (uint16_t)((s[i + 1] | s[i + 2] << 8) & 0x3FFF);
            if (!(s[i + 2] & 0x40)) fail("a VRAM run's address without $40 in its high byte: the VDP takes it as a read");
            for (int k = 0; k < s[i + 3]; k++) f_vram[(a + k) & 0x3FFF] = s[i + 4 + k];
            t += 106 + (vblank ? 23u : 31u) * s[i + 3];
            i += 4u + s[i + 3];
        } else if (op == 2) {
            char hex[3 * 16 + 1] = "";
            for (int k = 0; k < s[i + 1] && k < 16; k++) snprintf(hex + 3 * k, 4, " %02X", s[i + 2 + k]);
            logline("psg%s", hex);
            SIM_PSG(s + i + 2, s[i + 1], t);
            f_psg_bytes += s[i + 1];
            t += 75 + (real ? 51u : 52u) * s[i + 1];
            i += 2u + s[i + 1];
        } else if (op == 3) {
            f_reg[s[i + 2] & 7] = s[i + 1];
            t += 114;
            i += 3;
        } else if (vblank) { vblank = false; t += 54; i++; }
        else break;
    }
    (void)t;                            // (the simulator's: SIM_PSG)
    if (c.vb > f_worst_vb) f_worst_vb = c.vb;
    if (c.kit > f_worst_all) f_worst_all = c.kit;
    static bool told_vb, told_short;    // (each said once, not every frame)
    if (!in_blank && c.vb_vram) {
        if (!told_vb)
            fail("a list writes %u bytes of video RAM in its blank part, but starts straight after a list that ran into the next frame, "
                 "so it isn't in the blank: too fast there. Put them in its second part", c.vb_vram);
        else fails++;
        told_vb = true;
    } else if (c.vb > VBLANK_T - 600) fail("a list's vertical blank part takes %u T: the blank is %d", c.vb, VBLANK_T);
    if (f_is_b2b(&c)) {
        const uint32_t period = NOWAIT_T + c.real + NMI_T;
        f_b2b_lists++;
        if (period < f_b2b_min) f_b2b_min = period;
        if (period > f_b2b_max) f_b2b_max = period;
        if (period < FRAME_T) {
            if (!told_short)
                fail("a back-to-back list runs %u T by MAME's costs, %u T less than a frame: the console waits for the next frame "
                     "after it, a gap in the sound. Make it longer: MAME runs each of its %u sound bytes a cycle faster than "
                     "gbkernel.asm's header counts (porting.md, \"Lists back to back\")", period, FRAME_T - period, c.kit - START_T - c.real);
            else fails++;
            told_short = true;
        }
    } else if (c.kit > LIST_LIMIT) {
        fail("a list takes %u T: a frame is %d", c.kit, FRAME_T);
        // A list past a frame makes the console go straight on to the next
        // one, as MAME's kernel does. A plugin that does it on purpose (the
        // samples' way) says so, and then the lists are checked as that.
        static bool told_long;
        if (!told_long && c.vb == START_T + 54)
            printf("  (a list with an empty blank part, past a frame: if the lists run back to back on purpose, for samples, "
                   "build with parrotcart_frames(TARGET BACK_TO_BACK) and they are checked as back-to-back lists. "
                   "porting.md, \"Lists back to back\")\n");
        told_long = true;
    }
}

// the console takes a list: the one waiting, or the last again (back to back)
static void f_take(uint32_t t0, bool in_blank, uint32_t *real) {
    f_cost_t c = {0};
    if (f_list.waiting) {
        f_run(f_list.bytes, f_list.n, t0, f_b2b, in_blank);
        f_cost(f_list.bytes, f_list.n, &c, false);
        memcpy(f_last.bytes, f_list.bytes, f_list.n);
        f_last.n = f_list.n;
        f_ran = true;
        f_list.waiting = false;
        f_taken++;
    } else if (f_b2b && f_ran) {
        f_reruns++;
        f_run(f_last.bytes, f_last.n, t0, true, in_blank);
        f_cost(f_last.bytes, f_last.n, &c, false);
        if (f_is_b2b(&c)) f_reruns_long++;      // (a short one again, an idle page's, plays nothing twice)
    } else {
        c.real = 54 + 52;               // an empty list (0, 0)
    }
    *real = c.real;
}

static void f_frame(void) {
    if (!f_b2b) {
        f_frames++;
        if (f_list.waiting) {
            f_run(f_list.bytes, f_list.n, START_T, false, true);
            f_list.waiting = false;
            f_taken++;
        }
        return;
    }
    // the console's clock, in T: this NMI, and the list starts before the next
    const uint64_t nmi = f_ticks++ * (uint64_t)FRAME_T;
    const bool waited = f_next < 0;
    if (waited) f_next = (int64_t)(nmi + START_T);
    bool in_blank = waited;
    while ((uint64_t)f_next < nmi + FRAME_T) {
        f_frames++;                     // the kernel reads $FFF0+seq
        uint32_t real;
        f_take((uint32_t)((uint64_t)f_next - nmi), in_blank, &real);
        uint64_t end = (uint64_t)f_next + real, next_nmi = nmi + FRAME_T;
        bool past = false;
        while (next_nmi <= end) { end += NMI_T; next_nmi += FRAME_T; past = true; }
        if (!past) { f_next = -1; break; }  // it waits for the next NMI
        f_next = (int64_t)(end + NOWAIT_T);
        in_blank = false;
    }
}

void cvd_start(void) {}
void cvd_stage(uint32_t n) { (void)n; }
void cvf_start(const cvf_config_t *c) {
    (void)c;
    f_on = true;
    t_task = now_us;
    f_vram[0x1B00] = 0xD0;
#ifdef CVF_BACK_TO_BACK
    f_b2b = true;
#endif
    if (getenv("PC_BACK_TO_BACK") && strcmp(getenv("PC_BACK_TO_BACK"), "0")) f_b2b = true;
}
void cvf_task(uint32_t t) { (void)t; t_task = now_us; console_step(); }
void cvf_home(bool on) { cvk_home(on); }
void cvf_note(const char *s) { cvk_note(s); }
void cvf_note_now(void) {}
void cvf_on_exit(void (*fn)(void)) { f_exit = fn; }
void cvk_on_exit(void (*fn)(void)) { k_exit = fn; }

// the exit function, on the way back to the menu, as the cart runs it: with
// the watchdog set to its time (CVK_EXIT_MS, CVF_EXIT_MS) on the models'
// clock. If the time runs out first, the cart reboots into the menu where it
// was, without the note, and so does this, with a FAIL. True if it returned.
static jmp_buf exit_jmp;
static struct {                         // (static, so nothing of it is lost across the longjmp)
    void (*fn)(void);
    const char *name;
    unsigned ms;
    uint64_t t0;
} exit_now;
static uint64_t exit_end;
static void exit_watchdog(void) {
    if (leaving && exit_end && now_us > exit_end) longjmp(exit_jmp, 1);
}
static bool exit_run(void (*fn)(void), unsigned ms, const char *name) {
    if (!fn) return true;
    leaving = true;
    exit_now.fn = fn;
    exit_now.name = name;
    exit_now.ms = ms;
    exit_now.t0 = now_us;
    exit_end = now_us + (uint64_t)ms * 1000;
    if (setjmp(exit_jmp)) {
        exit_end = 0;
        fail("%s's function didn't return in its %u ms: on the cart the watchdog reboots into the menu then, "
             "without the note, and what it hadn't written is lost. Save as you go, and leave only the last "
             "changes for it", exit_now.name, exit_now.ms);
        return false;
    }
    exit_now.fn();
    exit_end = 0;
    logline("%s's function: %u ms of its %u", exit_now.name, (unsigned)((now_us - exit_now.t0) / 1000), exit_now.ms);
    return true;
}
uint32_t cvf_frames(void) { polled("cvf_task()"); console_step(); return f_frames; }
bool cvf_waiting(void) { return f_list.waiting; }
bool cvf_console_on(void) { return true; }
// what the two-sample bus loop (cvfserve.S) refused on the console's bus:
// the model's bus is clean, so nothing
void cvf_bus_counts(uint32_t *unsel, uint32_t *early, uint32_t *unhdr) { *unsel = *early = *unhdr = 0; }

// a controller as the frame kernel reports it (gbkernel.asm), low = pressed
static void f_controller(uint8_t held, int key_down, uint8_t *joy, uint8_t *fire, uint8_t *key) {
    static const uint8_t lines[12] = {10, 13, 7, 12, 2, 3, 14, 5, 1, 11, 9, 6};
    *joy = (uint8_t)(~held & 15);
    *fire = (uint8_t)((held & 16 ? 0 : 1) | (held & 32 ? 0 : 2));
    *key = key_down < 0 ? 15 : lines[key_down];
}

void cvf_input(uint8_t *joy, uint8_t *fire, uint8_t *key) { f_controller(joy_held, key_held, joy, fire, key); }
#ifdef CVF_CTRL2
void cvf_input2(uint8_t *joy, uint8_t *fire, uint8_t *key) { f_controller(joy2_held, key2_held, joy, fire, key); }
#endif

bool cvf_publish(const uint8_t *list, size_t n) {
    if (f_list.waiting) return false;
    if (n > CVF_LIST_MAX) { fail("a frame list of %zu bytes: CVF_LIST_MAX is %d", n, CVF_LIST_MAX); return false; }
    memcpy(f_list.bytes, list, n);
    f_list.n = n;
    f_list.waiting = true;
    f_cost_t c;
    const uint8_t b2b = f_cost(list, n, &c, false) && f_is_b2b(&c);
#ifdef CVF_CTRL2
    list_record('F', 1, 0, list, n, b2b);   // (1: the kernel reads controller 2, for tools/mame-replay.sh)
#else
    list_record('F', false, 0, list, n, b2b);
#endif
    return true;
}

// ---- the launch block, the card --------------------------------------------------
static cvl_t block;
static bool launched;
// CVL_BLOCK for the plugin (include/host_cvl.h): the 1K the menu leaves at
// CVL_ADDR on the cart, the launch block at its start. All zeros without a
// launch (PC_NO_LAUNCH), as a cold start's garbage would read: no block
#if defined(_MSC_VER) && !defined(__clang__)
__declspec(align(16)) unsigned char host_cvl_block[CVL_SIZE];
#else
_Alignas(16) unsigned char host_cvl_block[CVL_SIZE];
#endif
static int card_fd = -1;
static cvsd_info_t sd_info = {.hc = true, .mb = 64, .khz = 25000, .name = "MAC"};

const cvl_t *cvk_launch(void) { return launched ? &block : NULL; }
const cvl_t *cvf_launch(void) { return launched ? &block : NULL; }
bool cvsd_card_in(void) { return card_fd >= 0; }
bool cvsd_init(void) { now_us += 300000; return card_fd >= 0; }       // a card's start takes a while
// the card as the menu left it: started, so no wait (false with none, as the
// cart's says when there's no card that answers)
bool cvsd_resume(void) {
    sd_info.resumed = card_fd >= 0;
    return card_fd >= 0;
}
const cvsd_info_t *cvsd_info(void) { return &sd_info; }

bool cvsd_read(uint32_t lba, uint8_t *buf) {
    now_us += 600;
    exit_watchdog();
    sd_info.rd_sectors++;
    return card_fd >= 0 && pread(card_fd, buf, 512, (off_t)lba * 512) == 512;
}

// PC_CUT_WRITES=N: the power goes off after the card's first N writes: the
// next one doesn't happen, and the run stops there (exit 3), as a cart
// switched off at that moment. For trying a plugin's writes against power
// cuts at every point (test/run.sh's net test does every N).
static long cut_writes = -2;            // -2: not read yet, -1: none

bool cvsd_write(uint32_t lba, const uint8_t *buf) {
    now_us += 3000;
    exit_watchdog();                    // (a write the watchdog cuts off doesn't happen)
    if (cut_writes == -2) cut_writes = getenv("PC_CUT_WRITES") ? atol(getenv("PC_CUT_WRITES")) : -1;
    if (cut_writes >= 0 && sd_info.wr_sectors >= (uint32_t)cut_writes) {
        logline("power cut: the card's write %u (sector %u) didn't happen", (unsigned)sd_info.wr_sectors + 1, (unsigned)lba);
        fflush(log_file);
        printf("power cut after %ld card writes\n", cut_writes);
        fflush(stdout);
        _exit(3);
    }
    sd_info.wr_sectors++;
    return card_fd >= 0 && pwrite(card_fd, buf, 512, (off_t)lba * 512) == 512;
}

int cvsd_open_launched(fs_t *fs, const cvl_t *b, bool writable, fs_file_t *f) {   // as sdk/cvsd.c
    cvsd_launched_file(b, f);
    if (!b->path[0]) return FS_ENOFILE;
    if (!cvsd_card_in() || !cvsd_init()) return FS_EIO;
    int r = fs_mount(fs, cvsd_read);
    if (r != FS_OK) return r;
    if (writable) fs_set_writer(fs, cvsd_write);
    return fs_open(fs, f);
}

// the files the plugin needs, as the menu found them (firmware 1.11: the
// needs block); none given: as from an older menu, NULL
static const char *need_given[CVN_NEEDS];
static char need_path[CVN_NEEDS][256];
static fs_file_t need_file[CVN_NEEDS];
static int need_n;
const char *cvsd_need(int k, fs_file_t *f) {   // as sdk/cvsd.c
    if (!launched || k < 0 || k >= need_n) return NULL;
    if (f) *f = need_file[k];
    return need_path[k];
}
void cvsd_need_bad(int k) {
    if (!launched || k < 0 || k >= need_n) return;
    logline("cvsd_need_bad(%d): %s was the wrong file (the menu asks for another next time)", k, need_path[k]);
}

// the menu's part: find the file, fill in the block
static void launch(const char *id, const char *path) {
    memset(&block, 0, sizeof block);
    block.magic = CVL_LAUNCH;
    block.api = CVL_API;
    block.seq = 1;
    strncpy(block.plugin, id, sizeof block.plugin - 1);
    if (path && *path) {
        static fs_t fs;
        fs_file_t e;
        if (card_fd < 0 || fs_mount(&fs, cvsd_read) || fs_find(&fs, path, &e) || e.is_dir) { fprintf(stderr, "PC_OPEN: %s isn't a file on the card image\n", path); exit(2); }
        strncpy(block.path, path, sizeof block.path - 1);
        block.file_size = e.size;
        block.file_clus = e.first_clus;
        block.file_contig = e.contig;
    }
    if (getenv("PC_LIGHT_OFF") && atoi(getenv("PC_LIGHT_OFF"))) block.flags |= CVL_F_LIGHT_OFF;   // About this cart: Light Off
    cvl_seal(&block);
    launched = true;
    memcpy(host_cvl_block, &block, sizeof block);
    need_n = 0;
    for (int k = 0; k < CVN_NEEDS && need_given[k] && *need_given[k]; k++) {
        static fs_t fs;
        fs_file_t e;
        if (card_fd < 0 || fs_mount(&fs, cvsd_read) || fs_find(&fs, need_given[k], &e) || e.is_dir) {
            fprintf(stderr, "PC_NEED%d: %s isn't a file on the card image\n", k, need_given[k]);
            exit(2);
        }
        snprintf(need_path[k], sizeof need_path[k], "%s", need_given[k]);
        need_file[k] = e;
        need_n++;
    }
}

// ---- USB pads (cvpad.h), keyboard and mouse, MIDI out (the examples' own) ----------
void cvpad_init(void) { logline("usb: the port is a host"); }
void cvpad_task(void) {}
bool cvpad_get(int n, gamepad_t *p) {
    if (n < 0 || n >= CVUSB_PAD_MAX || !pad_in[n]) return false;
    *p = pad_state[n];
    return true;
}
int cvpad_count(void) { return pad_in[0] + pad_in[1]; }
bool cvpad_seen(void) { return pad_in[0] || pad_in[1]; }
uint32_t cvpad_task_max_us(void) { return 50; }
const char *cvpad_kind(int n) { return n >= 0 && n < CVUSB_PAD_MAX && pad_in[n] ? pad_kind[n] : NULL; }
bool cvpad_info(int n, cvpad_info_t *o) { (void)n; (void)o; return false; }
void cvpad_info_lap(int n) { (void)n; }
void cvpad_set_log(void (*fn)(const char *)) { (void)fn; }
void cvpad_set_tick(void (*fn)(void)) { (void)fn; }

uint32_t cvpad_dirs(const gamepad_t *p) {                 // as sdk/cvpad.c
    uint32_t d = p->buttons & (GP_UP | GP_DOWN | GP_LEFT | GP_RIGHT);
    if (!d) {
        if (p->ly > 820) d |= GP_UP;
        if (p->ly < -820) d |= GP_DOWN;
        if (p->lx < -820) d |= GP_LEFT;
        if (p->lx > 820) d |= GP_RIGHT;
    }
    return d;
}

void usbin_init(void) { logline("usb: the port is a host"); }
void usbin_task(void) {}
void usbin_count(int *kb, int *mice) { *kb = kb_count; *mice = mouse_seen; }
bool usbin_mouse(int *dx, int *dy, uint8_t *b) { *dx = mouse_dx; *dy = mouse_dy; *b = mouse_btn; mouse_dx = mouse_dy = 0; return mouse_seen; }
bool usbin_key(uint8_t *usage, uint8_t *mods, bool *down) {
    if (kq_at >= kq_n) return false;
    *usage = kq[kq_at].usage;
    *mods = 0;
    *down = kq[kq_at++].down;
    return true;
}

static bool midi_on;
static uint32_t midi_bytes;
void usbmidi_start(void) { midi_on = true; logline("usb: the port is a MIDI device"); }
void usbmidi_stop(void) { midi_on = false; }
void usbmidi_task(void) {}
bool usbmidi_mounted(void) { return midi_on && computer; }
bool usbmidi_host_seen(void) { return midi_on && computer; }
uint32_t usbmidi_dropped(void) { return 0; }
bool usbmidi_write(const uint8_t *m, uint32_t n) {
    char hex[3 * 16 + 1] = "";
    for (uint32_t k = 0; k < n && k < 16; k++) snprintf(hex + 3 * k, 4, " %02X", m[k]);
    logline("midi%s", hex);
    midi_bytes += n;
    SIM_MIDI(m, n, false);
    return true;
}

// ---- cvusb.h: the SDK's USB features ------------------------------------------------
static cvusb_mode_t usb_mode;
static uint64_t usb_t0;
static bool usb_midi_dev;               // a MIDI device on the hub (it has sent something)
static cvkeys_t usb_keys;
static cvkey_t usb_kq[32];              // as sdk/cvusb.c's: rings that keep 31 and 63
static int usb_kq_head, usb_kq_tail;
static cvmouse_t usb_mice;
static struct { int n; uint8_t m[3]; } usb_mq[64];
static int usb_mq_head, usb_mq_tail;
static uint32_t usb_midi_dropped;
#if CVUSB_MIDI_TIMED
// MIDI_TIMED's queue and its timer (below)
static uint8_t usb_tq_buf[4096];
static cvmidiq_t usb_tq;
static uint32_t usb_tq_lead;
static repeating_timer_t usb_tq_timer;
static void usb_tq_start(void);
#endif

static void usb_mode_now(cvusb_mode_t m) {
    if (m == usb_mode) return;
    usb_mode = m;
    if (m == CVUSB_HOST) logline("usb: the port is a host");
    if (m == CVUSB_DEVICE) logline("usb: the port is a MIDI device, on a computer");
    if (m == CVUSB_ASKING) logline("usb: a computer is asking its user");
}

// the keyboard's reports, read by the SDK's own cvusb_keys.c
static void usb_key_event(const cvkey_t *k, void *ctx) {
    (void)ctx;
    const int next = (usb_kq_tail + 1) % 32;
    if (usb_mode != CVUSB_HOST || !CVUSB_KEYBOARD || next == usb_kq_head) return;     // full: dropped
    usb_kq[usb_kq_tail] = *k;
    usb_kq_tail = next;
}

static void usb_key_report(void) {
    uint8_t r[8] = {kb_mods, 0};
    memcpy(r + 2, kb_down, 6);
    cvkeys_report(&usb_keys, r, 8, usb_key_event, NULL);
}

// a USB keyboard's key went down or up, by its HID usage: the modifiers
// (E0-E7) are bits of its boot report's first byte, the rest among its six
// keys; for the SDK's reader (cvusb_keys.c), and the example's own (usbin_*)
static void usb_key(uint8_t u, bool down) {
    kb_count = 1;
    if (kq_at >= kq_n) kq_at = kq_n = 0;    // all taken: the queue starts again
    if (kq_n < 64) { kq[kq_n].usage = u; kq[kq_n++].down = down; }
    if (u >= 0xE0 && u <= 0xE7) {
        const uint8_t bit = (uint8_t)(1u << (u - 0xE0));
        kb_mods = down ? (uint8_t)(kb_mods | bit) : (uint8_t)(kb_mods & ~bit);
    } else {
        for (int i = 0; i < 6; i++) if (kb_down[i] == u) kb_down[i] = 0;
        if (down) for (int i = 0; i < 6; i++) if (!kb_down[i]) { kb_down[i] = u; break; }
    }
    usb_key_report();
}

// a USB mouse moved, or its buttons or wheel did: for the SDK's reader, and
// the example's own
static void usb_mouse(int dx, int dy, uint8_t buttons, int wheel) {
    mouse_seen = 1;
    mouse_dx += dx;
    mouse_dy += dy;
    mouse_btn = buttons;
    if (usb_mode != CVUSB_HOST || !CVUSB_MOUSE) return;
    do {                                // a report moves 127 at most
        const int x = dx > 127 ? 127 : dx < -127 ? -127 : dx, y = dy > 127 ? 127 : dy < -127 ? -127 : dy;
        const int w = wheel > 127 ? 127 : wheel < -127 ? -127 : wheel;
        const uint8_t r[4] = {buttons, (uint8_t)x, (uint8_t)y, (uint8_t)w};
        cvmouse_report(&usb_mice, r, 4);
        dx -= x;
        dy -= y;
        wheel -= w;
    } while (dx || dy || wheel);
}

// MIDI bytes as USB-MIDI packets and back, by the SDK's own cvusb_midi.c:
// what a MIDI device on the hub plays (a host), or what the computer sends
// (a device)
static void usb_midi_bytes(const uint8_t *bytes, uint32_t n) {
    uint8_t pk[64][4], st = 0, m[3];
    if (usb_mode == CVUSB_HOST) usb_midi_dev = true;
    const bool on = (usb_mode == CVUSB_HOST && CVUSB_MIDI_IN) || (usb_mode == CVUSB_DEVICE && CVUSB_MIDI_OUT);
    const int k = cvmidi_pack(bytes, n, pk, 64, &st);
    for (int i = 0; on && i < k; i++) {
        const int len = cvmidi_msg(pk[i], m);
        if (!len) continue;
        const int next = (usb_mq_tail + 1) % 64;
        if (next == usb_mq_head) { usb_midi_dropped++; continue; }
        usb_mq[usb_mq_tail].n = len;
        memcpy(usb_mq[usb_mq_tail].m, m, 3);
        usb_mq_tail = next;
    }
}

static void usb_midi_in(const char *hex) {
    uint8_t bytes[64];
    uint32_t n = 0;
    for (char *p = (char *)hex; *p && n < sizeof bytes;) {
        bytes[n++] = (uint8_t)strtol(p, &p, 16);
        if (*p == ',') p++;
    }
    usb_midi_bytes(bytes, n);
}

void cvusb_start(void) {
    if (usb_mode != CVUSB_NONE) return;
    usb_t0 = now_us;
#if CVUSB_MIDI_TIMED
    usb_tq_start();
#endif
    if (CVUSB_MIDI_OUT) {
        usb_mode = CVUSB_WAITING;
        logline("usb: looking for a computer");
    } else {
        usb_mode_now(CVUSB_HOST);
    }
}

void cvusb_host_now(void) {
    if (CVUSB_HOST_FEATURES && (usb_mode == CVUSB_WAITING || usb_mode == CVUSB_ASKING)) {
#if CVUSB_MIDI_TIMED
        cvmidiq_init(&usb_tq, usb_tq_buf, sizeof usb_tq_buf);   // as cvusb.c: nothing went to a computer
#endif
        usb_mode_now(CVUSB_HOST);
    }
}

void cvusb_task(void) {
    console_step();
    if (usb_mode != CVUSB_WAITING && usb_mode != CVUSB_ASKING) return;
    const uint64_t dt = now_us - usb_t0;
    if (computer && dt >= 300000) usb_mode_now(CVUSB_DEVICE);
    else if (computer_asks && dt >= 700000 && dt < 60000000) usb_mode_now(CVUSB_ASKING);
    else if (CVUSB_HOST_FEATURES && dt >= (computer_asks ? 60000000u : 1500000u)) cvusb_host_now();
}

cvusb_mode_t cvusb_mode(void) { return usb_mode; }

const char *cvusb_mode_name(cvusb_mode_t m) {            // as sdk/cvusb.c
    switch (m) {
    case CVUSB_WAITING: return "LOOKING FOR A COMPUTER";
    case CVUSB_ASKING:  return "ALLOW IT ON THE COMPUTER";
    case CVUSB_DEVICE:  return "ON A COMPUTER";
    case CVUSB_HOST:    return "HOST";
    default:            return "OFF";
    }
}

void cvusb_status(cvusb_status_t *s) {
    memset(s, 0, sizeof *s);
    if (usb_mode == CVUSB_HOST) {
        s->pads = (uint8_t)(CVUSB_PADS ? cvpad_count() : 0);
        s->keyboards = (uint8_t)(CVUSB_KEYBOARD && kb_count);
        s->mice = (uint8_t)(CVUSB_MOUSE && mouse_seen);
        s->midi = CVUSB_MIDI_IN && usb_midi_dev;
    }
    if (usb_mode == CVUSB_DEVICE) s->midi = true;
}

uint32_t cvusb_task_max_us(void) { return 50; }
bool cvusb_pad(int n, gamepad_t *p) { return usb_mode == CVUSB_HOST && CVUSB_PADS && cvpad_get(n, p); }
bool cvpad_held(uint32_t buttons) {
    for (int n = 0; n < CVUSB_PAD_MAX; n++)
        if (pad_in[n] && (pad_state[n].buttons & buttons) == buttons) return true;
    return false;
}
const char *cvusb_pad_kind(int n) { return usb_mode == CVUSB_HOST && CVUSB_PADS ? cvpad_kind(n) : NULL; }
uint32_t cvusb_pad_dirs(const gamepad_t *p) { return cvpad_dirs(p); }

bool cvusb_key(cvkey_t *k) {
    if (usb_kq_head == usb_kq_tail) return false;
    *k = usb_kq[usb_kq_head];
    usb_kq_head = (usb_kq_head + 1) % 32;
    return true;
}

bool cvusb_mouse(cvmouse_t *m) {
    *m = usb_mice;
    usb_mice.dx = usb_mice.dy = usb_mice.wheel = 0;
    return usb_mode == CVUSB_HOST && CVUSB_MOUSE && mouse_seen;
}

int cvusb_midi_read(uint8_t msg[3]) {
    if (usb_mq_head == usb_mq_tail) return 0;
    const int n = usb_mq[usb_mq_head].n;
    memcpy(msg, usb_mq[usb_mq_head].m, 3);
    usb_mq_head = (usb_mq_head + 1) % 64;
    return n;
}

// a message out: to the log (its first 16 bytes) and to the simulator's MIDI
static void usb_midi_out(const uint8_t *m, uint32_t n, bool to_device) {
    char hex[3 * 16 + 1] = "";
    for (uint32_t k = 0; k < n && k < 16; k++) snprintf(hex + 3 * k, 4, " %02X", m[k]);
    logline("midi%s%s", hex, to_device ? " (to the MIDI device)" : "");
    midi_bytes += n;
    SIM_MIDI(m, n, to_device);
}

#if CVUSB_MIDI_TIMED
// MIDI_TIMED as sdk/cvusb.c has it: the SDK's queue (cvmidiq.c), sent from a
// 1 ms repeating timer at each message's stamp + lead. The models' timers
// keep their times through sleeps and busy waits (above), so a busy
// stretch made with busy_wait_us() is one the timer goes on through.

static bool usb_tq_tick(repeating_timer_t *rt) {
    (void)rt;
    static uint8_t m[sizeof usb_tq_buf];
    int n;
    while ((n = cvmidiq_peek(&usb_tq, (uint32_t)now_us, usb_tq_lead, m, sizeof m)) != 0) {
        if (n > 0) usb_midi_out(m, (uint32_t)n, usb_mode == CVUSB_HOST);
        cvmidiq_pop(&usb_tq, (uint32_t)now_us, usb_tq_lead);
    }
    return true;
}

static void usb_tq_start(void) {
    cvmidiq_init(&usb_tq, usb_tq_buf, sizeof usb_tq_buf);
    if (!usb_tq_timer.alarm_id) add_repeating_timer_us(-1000, usb_tq_tick, NULL, &usb_tq_timer);
}

void cvusb_midi_lead(uint32_t us) { usb_tq_lead = us; }
uint32_t cvusb_midi_late_max(void) { return usb_tq.late_max; }

bool cvusb_midi_send_at(uint32_t stamp, const uint8_t *m, uint32_t n) {
    const bool to_computer = usb_mode == CVUSB_DEVICE && CVUSB_MIDI_OUT;
    const bool to_device = usb_mode == CVUSB_HOST && CVUSB_MIDI_IN && usb_midi_dev;
    if (!to_computer && !to_device) return false;
    if ((to_device && n > 64 * 3) || !cvmidiq_push(&usb_tq, stamp, m, n)) {
        usb_midi_dropped++;
        return false;
    }
    return true;
}

bool cvusb_midi_send(const uint8_t *m, uint32_t n) { return cvusb_midi_send_at((uint32_t)now_us, m, n); }
#else
bool cvusb_midi_send(const uint8_t *m, uint32_t n) {
    const bool to_computer = usb_mode == CVUSB_DEVICE && CVUSB_MIDI_OUT;
    const bool to_device = usb_mode == CVUSB_HOST && CVUSB_MIDI_IN && usb_midi_dev;
    if (!to_computer && !to_device) return false;
    usb_midi_out(m, n, to_device);
    return true;
}
#endif

uint32_t cvusb_midi_dropped(void) { return usb_midi_dropped; }

// ---- the heap, the watchdog, a stack to watch, the flash ---------------------------
// What emulator plugins call beside the kernels, answered so they build and
// run here as they are. Each is weak, so a plugin that defines one
// itself keeps its version. The heap's figures are about what the cart has once
// a plugin of a few hundred K is loaded; this computer's malloc has room.
#if defined(__GNUC__) || defined(__clang__)
#define HOST_WEAK __attribute__((weak))
#else
#define HOST_WEAK
#endif
#ifdef SIM_FREE_RAM
#define HOST_FREE_RAM SIM_FREE_RAM
#else
#define HOST_FREE_RAM 307200
#endif
HOST_WEAK uint32_t cvheap_free(void) { return HOST_FREE_RAM; }
HOST_WEAK uint32_t cvheap_largest(void) { return HOST_FREE_RAM; }
HOST_WEAK uint32_t cvheap_reserve(void) { return HOST_FREE_RAM; }
watchdog_hw_t host_watchdog_hw;
HOST_WEAK void watchdog_enable(uint32_t delay_ms, bool pause_on_debug) {
    (void)delay_ms;
    (void)pause_on_debug;
    host_watchdog_hw.ctrl |= WATCHDOG_CTRL_ENABLE_BITS;
}
HOST_WEAK void watchdog_update(void) {}
HOST_WEAK bool watchdog_caused_reboot(void) { return false; }
HOST_WEAK void cvd_stack(void *base, uint32_t bytes) { (void)base; (void)bytes; }
HOST_WEAK uint32_t cvd_stack_used(void) { return 0; }
HOST_WEAK bool cvxip_fast(void) { return true; }

// ---- the PSRAM -------------------------------------------------------------------
uint8_t host_psram[CVPSRAM_SIZE];
bool cvpsram_init(void) { return !getenv("PC_NO_PSRAM"); }
const uint8_t *cvpsram_id(void) { static const uint8_t id[8] = {0x0D, 0x5D, 0x52, 0xA2, 0x64, 0x31, 0x91, 0x31}; return id; }

// ---- the frames, and the end -------------------------------------------------------
// the TV's picture: either kernel's VRAM and registers, as the VDP shows them (tms9918.h)
static void picture(uint8_t pic[VDP_H][VDP_W]) {
    tms_picture(f_on ? f_vram : k_vram, f_on ? f_reg : k_reg, pic);
}

static void snapshot(const char *name) {
    static uint8_t pic[VDP_H][VDP_W];
    picture(pic);
    png(name, pic);
}

static void finish(void) {
    static bool done;
    if (done) return;
    done = true;
    if (end_why) logline("%s held for 2 s", end_why);
    if (CVUSB_PICO_UF2 && (drv[DRV_STICK].in || drv[DRV_STICK].reads || drv[DRV_STICK].writes))
        logline("pico: the USB stick was read %u times and written %u times", drv[DRV_STICK].reads, drv[DRV_STICK].writes);
    if (k_on) k_frame();                // a list still out runs
    if (f_on) f_frame();
    if (f_b2b_lists)
        logline("%u lists back to back, %u to %u T each by MAME's costs, %u run again (%u of them lists of samples)", f_b2b_lists,
                f_b2b_min, f_b2b_max, f_reruns, f_reruns_long);
    const bool returned = exit_run(k_exit, CVK_EXIT_MS, "cvk_on_exit") && exit_run(f_exit, CVF_EXIT_MS, "cvf_on_exit");
    if (returned) logline("%s: back to the menu, its bottom line \"%s\"", end_why ? "the controllers" : "RESET", note);
    else logline("%s: back to the menu where it was, with no note (the watchdog)", end_why ? "the controllers" : "RESET");
    if (k_on && cvs_seen && memcmp(k_vram, cvs_seen->vdp.vram, VRAM_SIZE)) fail("the console's VRAM isn't what the SDK thinks it is");
    if (clash_updates > CLASH_SHOWN)
        fail("and %u more screen updates drew three colours in an 8-pixel run (%u updates, %u runs in all)",
             clash_updates - CLASH_SHOWN, clash_updates, clash_runs);
    snapshot("screen");
    printf("  %u ms, %u lists", (unsigned)(now_us / 1000), lists_sent);
    if (k_on) printf(", %u sound changes", sounds_sent);
    if (f_on) printf(" (%u taken in %u frames; longest: blank part %u T of %d, list %u T of %d), %u PSG bytes", f_taken, f_frames,
                     f_worst_vb, VBLANK_T, f_worst_all, FRAME_T, f_psg_bytes);
    if (f_b2b_lists)
        printf(", %u lists back to back (%u to %u T each by MAME's costs, %u run again, %u of them lists of samples)", f_b2b_lists,
               f_b2b_min, f_b2b_max, f_reruns, f_reruns_long);
    if (midi_bytes) printf(", %u MIDI bytes", midi_bytes);
    printf(", note \"%s\"%s\n", note, fails ? " -- FAILED" : "");
    fclose(log_file);
    fclose(listf);
    if (soundf) {
        sound_record();                 // (to the end of the run)
        fclose(soundf);
    }
    SIM_END();
    exit(fails ? 1 : 0);
}

// back to the menu from the controllers, as cvk_task() and cvf_task() look for it
static void home_step(void) {
    static cvhome_t home;
    if (home_off || !(k_on || f_on)) return;
    const bool console = cvhome_console(joy_held & 16, joy_held & 32, key_held == 10 ? 9 : 15);
    bool pad = false;
    for (int n = 0; n < CVUSB_PAD_MAX; n++)
        if (pad_in[n] && (pad_state[n].buttons & CVHOME_PAD) == CVHOME_PAD) pad = true;
    if (!cvhome_step(&home, (uint32_t)now_us, console || pad)) return;
    end_why = console ? "both fire buttons and *" : "a USB pad's Select and Start";
    finish();
}

static void console_step(void) {
    if (leaving) return;
    timers_run();
    while (now_us >= next_frame) {
        script_step(next_frame);        // (the words due by this frame, when the clock has jumped past several)
        next_frame += FRAME_US;
        if (k_on) k_frame();
        if (f_on) f_frame();
        SIM_FRAME();
        home_step();
    }
    script_step(now_us);
    if (now_us >= end_us) finish();
}

#ifdef SIGALRM
// PC_WALL: the run's time on this computer is up (async-signal-safe: write and _exit only).
// (Windows has no SIGALRM: there the simulator's runs have no such limit.)
static void wall_up(int sig) {
    (void)sig;
    static const char msg[] = "FAIL: the run took longer than PC_WALL seconds of this computer's time, and was stopped\n";
    if (write(1, msg, sizeof msg - 1) < 0) {}
    _exit(3);
}
#endif

int main(void) {
    char path[1024];
#ifdef SIGALRM
    const char *wall = getenv("PC_WALL");
    const unsigned wall_s = wall ? (unsigned)atoi(wall) : 600;
    if (wall_s) {
        signal(SIGALRM, wall_up);
        alarm(wall_s);
    }
#endif
    if (getenv("PC_OUT")) out_dir = getenv("PC_OUT");
    if (getenv("PC_END")) end_us = (uint32_t)atoi(getenv("PC_END")) * 1000u;
    snprintf(path, sizeof path, "%s/log.txt", out_dir);
    log_file = fopen(path, "w");
    snprintf(path, sizeof path, "%s/lists.bin", out_dir);
    listf = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/sound.bin", out_dir);
    remove(path);                       // (cvk_start() makes it: a frame plugin's sound is in its lists)
    if (!log_file || !listf) { perror(out_dir); return 2; }
    if (getenv("PC_SCRIPT")) script_at = script = strdup(getenv("PC_SCRIPT"));
    if (getenv("PC_CARD") && (card_fd = open(getenv("PC_CARD"), O_RDWR)) < 0) { perror(getenv("PC_CARD")); return 2; }
    for (int k = 0; k < CVN_NEEDS; k++) {
        char v[24];                     // (room for any int: GCC checks)
        snprintf(v, sizeof v, "PC_NEED%d", k);
        need_given[k] = getenv(v);
    }
    if (!getenv("PC_NO_LAUNCH")) launch(getenv("PC_ID") ? getenv("PC_ID") : "test.plugin", getenv("PC_OPEN"));
    plugin_main();
    fail("the plugin's main() returned");
    finish();
    return 1;
}
