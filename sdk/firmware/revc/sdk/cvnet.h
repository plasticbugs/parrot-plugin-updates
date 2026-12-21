// cvnet.h -- Wi-Fi for a plugin, through Parrot Wi-Fi: a Raspberry Pi Pico 2 W
// running PARROTWIFI.UF2, plugged into the cart's powered USB hub. The
// adapter joins the network, does the HTTPS and checks the certificates;
// the cart asks it for a URL and gets the body back. Its protocol is
// PROTOCOL.md in the parrot-wifi repository.
//
// A plugin turns it on in its CMakeLists.txt:
//
//   cvcart_features(myplugin NET CARD)
//
// NET makes the USB port a host (as PADS does) with TinyUSB's CDC host for
// the adapter. With CARD as well, cvnet_get_file() fetches into a file on
// the card. Plugins that don't ask for NET build exactly as before.
//
// The loop:
//
//   cvusb_start();                    once, after cvk_start() or cvf_start()
//   for (;;) {
//       cvusb_task();
//       cvnet_poll();                 every pass: the adapter's replies, the
//       ...                           download's writes to the card (a few
//   }                                 ms while one runs)
//
// One request at a time: cvnet_scan(), cvnet_join(), cvnet_forget(),
// cvnet_get() or cvnet_get_file() starts it and returns CVNET_BUSY, or an
// error at once (no adapter, another request running, a bad argument).
// Then cvnet_job() says CVNET_BUSY until it has ended, and then how: 0 or
// a CVNET_E_* error, which cvnet_words() puts into plain words for the
// screen. cvnet_cancel() stops a request.
//
// The adapter answers on its own: cvnet_adapter() and cvnet_wifi() are
// always up to date (the adapter reports a change, and cvnet_poll() asks
// for its status every few seconds when nothing else is going on).
//
// RAM: about 10 KB of buffers, and TinyUSB's host if the plugin has no other
// USB host feature (sdk/README.md has the sizes).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CVNET_CARD
#define CVNET_CARD 0                    // NET with CARD: cvnet_get_file()
#endif
#if CVNET_CARD
#include "../sdplayer/fsro.h"
#endif

// ---- results ----------------------------------------------------------------------
enum {
    CVNET_OK = 0,
    CVNET_BUSY = 1,                     // started, or still running
    CVNET_E_NO_ADAPTER = -1,            // no Parrot Wi-Fi on the hub
    CVNET_E_LOST = -2,                  // the adapter went away during the request
    CVNET_E_TIMEOUT = -3,               // the adapter didn't answer in time
    CVNET_E_ADAPTER = -4,               // the adapter said no: cvnet_job_t's why (CVNET_GET_*, CVNET_WHY_*)
    CVNET_E_BUSY = -5,                  // a request is running already
    CVNET_E_ARG = -6,                   // a bad argument (an SSID over 32 bytes, a URL over 1000)
    CVNET_E_SIZE = -7,                  // the body wasn't the size it should be
    CVNET_E_SHA = -8,                   // the body's SHA-256 isn't the one it should be
    CVNET_E_CARD = -9,                  // the card: couldn't make, write or read back the file
    CVNET_E_EXISTS = -10,               // cvnet_get_file(): the file is there already
    CVNET_E_FULL = -11,                 // cvnet_get_file(): no room on the card
    CVNET_E_STOPPED = -12,              // cvnet_get(): the plugin's function said stop
    CVNET_E_CANCELLED = -13,            // cvnet_cancel()
    CVNET_E_TOO_BIG = -14,              // cvnet_get(): more than max bytes
    CVNET_E_NO_RADIO = -15,             // the adapter is a Pico 2 with no Wi-Fi chip: it needs a Pico 2 W
    CVNET_E_OLD = -16,                  // the adapter's firmware is too old for that (protocol 1)
};

// ---- the adapter and its Wi-Fi --------------------------------------------------------
// Call every pass of the loop.
void cvnet_poll(void);

// A Parrot Wi-Fi adapter is plugged in and has answered.
bool cvnet_adapter(void);

// Its firmware version ("0.1.0"), "" with none.
const char *cvnet_adapter_version(void);

// For a diagnostic page: the adapter's link as cvnet.c has it.
typedef struct {
    uint32_t port;                      // cvnet_port_id(): 0 with no adapter's serial port, else changes at each mount
    uint8_t state;                      // 0 none, 1 asking who it is (HELLO), 2 answered, 3 never answered (not one)
    uint8_t hello_tries;                // HELLOs sent since it came
    bool hello_v1;                      // it refused protocol 2's HELLO, so it was asked as protocol 1
    uint16_t mounts, umounts;           // the adapter's serial port seen to come and go (TinyUSB's CDC callbacks)
} cvnet_link_t;
void cvnet_link(cvnet_link_t *l);

enum {                                  // cvnet_wifi_t.state, as the adapter has it
    CVNET_WIFI_NONE = 0,                // no network saved
    CVNET_WIFI_JOINING = 1,
    CVNET_WIFI_ONLINE = 2,
    CVNET_WIFI_OFFLINE = 3,             // a network is saved but not joined: why says why
};
enum {                                  // cvnet_wifi_t.why, and a join's
    CVNET_WHY_OK = 0,
    CVNET_WHY_NOT_FOUND = 1,
    CVNET_WHY_PASSWORD = 2,
    CVNET_WHY_NO_ADDRESS = 3,
    CVNET_WHY_TIMEOUT = 4,
    CVNET_WHY_LOST = 5,
    CVNET_WHY_CHIP = 6,
    CVNET_WHY_BAD_REQUEST = 7,
};

typedef struct {
    uint8_t state;                      // CVNET_WIFI_*
    uint8_t why;                        // CVNET_WHY_*
    int8_t rssi;                        // the signal in dBm, 0 when not online
    bool saved;                         // a network is saved on the adapter
    uint8_t ip[4];
    char ssid[33];                      // the network joined, being joined or saved ('?' for bytes outside ASCII)
} cvnet_wifi_t;

// The adapter's last word on Wi-Fi. False (and *w all 0) with no adapter.
bool cvnet_wifi(cvnet_wifi_t *w);

// ---- requests -------------------------------------------------------------------------
typedef struct {
    int8_t rssi;                        // dBm: -50 strong, -80 weak
    bool secure;                        // it needs a password
    uint8_t channel;
    char ssid[33];                      // '?' for bytes outside ASCII
} cvnet_net_t;

// The networks in range: start a scan (2 to 4 seconds). When it has ended
// with 0, cvnet_scan_list() copies them, strongest first.
int cvnet_scan(void);
int cvnet_scan_list(cvnet_net_t *nets, int max);

// Join a network (up to 30 seconds), and keep it in the adapter's flash if
// save. An empty password is an open network. It ends with 0 once online,
// else CVNET_E_ADAPTER with cvnet_job_t's why (CVNET_WHY_PASSWORD ...).
int cvnet_join(const char *ssid, const char *password, bool save);

// Leave the network and forget it.
int cvnet_forget(void);

// Fetch an https:// (or http://) URL, up to 1000 characters; the adapter
// follows redirects. The body goes to fn(ctx, data, n) a piece at a time,
// in order, from cvnet_poll(); fn returns false to stop the fetch
// (CVNET_E_STOPPED). A body over max bytes stops it with CVNET_E_TOO_BIG.
typedef bool (*cvnet_sink_t)(void *ctx, const uint8_t *data, uint32_t n);
int cvnet_get(const char *url, cvnet_sink_t fn, void *ctx, uint32_t max);

#if CVNET_CARD
// Fetch url into a new file `name` (ASCII) in the card's folder dir: the
// file is made `size` bytes long first (CVNET_E_EXISTS if it is there,
// CVNET_E_FULL if the card has no room; on FAT16 and FAT32 also if the file
// needs more than 256 clusters, as fsro makes a file in one go of 256 at
// most: 1 MB in 4K clusters, 8 MB in 32K), the body written into it as it
// comes, and the body must be exactly size bytes. Then the file is read
// back from the card, and its SHA-256 must be the body's, and sha256's if
// that isn't NULL. Any failure deletes the file. fs is the mounted card
// with writes (cvsd_open_launched(..., true, ...) or fs_mount and
// fs_set_writer): its open file is the download's while it runs.
int cvnet_get_file(const char *url, fs_t *fs, const char *dir, const char *name, uint32_t size,
                   const uint8_t sha256[32]);
#endif

// Stop the request running (it ends with CVNET_E_CANCELLED; a file being
// fetched is deleted).
void cvnet_cancel(void);

enum {                                  // cvnet_job_t.kind
    CVNET_JOB_NONE, CVNET_JOB_SCAN, CVNET_JOB_JOIN, CVNET_JOB_FORGET, CVNET_JOB_GET, CVNET_JOB_FILE,
    CVNET_JOB_SETUP, CVNET_JOB_SETUP_STOP, CVNET_JOB_BOOTSEL,
};
enum {                                  // cvnet_job_t.phase, for a fetch
    CVNET_PHASE_ASKING,                 // asked, nothing back yet
    CVNET_PHASE_RECEIVING,              // the body is coming
    CVNET_PHASE_CHECKING,               // cvnet_get_file(): reading the file back
};
enum {                                  // cvnet_job_t.why for a fetch the adapter ended (PROTOCOL.md's END results)
    CVNET_GET_OK = 0, CVNET_GET_NO_WIFI = 1, CVNET_GET_BAD_URL = 2, CVNET_GET_DNS = 3, CVNET_GET_CONNECT = 4,
    CVNET_GET_TLS = 5, CVNET_GET_CERT = 6, CVNET_GET_HTTP = 7, CVNET_GET_REDIRECT = 8, CVNET_GET_TIMEOUT = 9,
    CVNET_GET_CUT = 10, CVNET_GET_HOST = 11, CVNET_GET_CANCELLED = 12, CVNET_GET_MEMORY = 13,
};

#define CVNET_NO_LENGTH 0xFFFFFFFFu

typedef struct {
    uint8_t kind;                       // CVNET_JOB_*
    uint8_t phase;                      // CVNET_PHASE_*
    uint8_t why;                        // with CVNET_E_ADAPTER: a fetch's CVNET_GET_*, a join's CVNET_WHY_*
    uint16_t http;                      // a fetch: the HTTP status, once known
    uint32_t length;                    // a fetch: the body's length as the server gave it, else CVNET_NO_LENGTH
    uint32_t got;                       // a fetch: body bytes so far (CHECKING: bytes read back)
    int32_t detail;                     // the adapter's detail for a failed fetch (for a log)
    uint8_t sha256[32];                 // a fetch that ended with 0: the body's SHA-256
} cvnet_job_t;

// The request: CVNET_BUSY while it runs, then how it ended (until the next
// one starts); 0 with none yet. *j (may be NULL) gets its progress.
int cvnet_job(cvnet_job_t *j);

// Plain words for a request's end ("The password is wrong."), for the
// screen: under 80 characters, upper and lower case.
const char *cvnet_words(int result, const cvnet_job_t *j);

// ---- protocol 2: features, setup from a phone, the bootloader ------------------------
// cvnet.c asks the adapter for protocol 2 (Parrot Wi-Fi 0.2.0 and later)
// and takes protocol 1 from an older one, which has none of what follows
// (its requests end with CVNET_E_OLD at once).

// The protocol the adapter speaks: 1 or 2, 0 with none.
int cvnet_adapter_protocol(void);

#define CVNET_FEAT_SETUP    0x0001u     // cvnet_setup_start()
#define CVNET_FEAT_BOOTSEL  0x0002u     // cvnet_bootsel()
#define CVNET_FEAT_NO_RADIO 0x0004u     // no Wi-Fi chip answered: a Pico 2, not a Pico 2 W
// The adapter's features (CVNET_FEAT_*), 0 with none or a protocol 1 one.
uint16_t cvnet_adapter_features(void);

// Setup mode: the adapter starts a Wi-Fi network of its own (WPA2, its
// password made fresh each time) for a phone to join. Most phones then open
// its sign-in page by itself. An iPhone that joined from its camera's QR
// code doesn't (iOS shows it once Settings > Wi-Fi is opened): once the
// phase is PHONE, show the page's address ("http://" page "/") as a second
// QR code, and say to tap the network in the phone's Wi-Fi settings. The
// page lists the networks; the user picks one there, types its password on
// the phone, and the adapter joins it and saves it. The password the user
// types never comes to the cart. A request: it ends
// with 0 once setup's network is up (cvnet_setup() then has its name and
// password, for the screen and a QR code), CVNET_E_NO_RADIO, or CVNET_E_OLD.
// Setup stops by itself 10 seconds after the adapter is online, after 15
// minutes, and when the plugin ends (the adapter sees the cart go).
int cvnet_setup_start(void);
// Stop it (a request, a moment).
int cvnet_setup_stop(void);

enum {                                  // cvnet_setup_t.phase
    CVNET_SETUP_OFF = 0,                // not running
    CVNET_SETUP_WAITING = 1,            // the network is up, no phone on it yet
    CVNET_SETUP_PHONE = 2,              // a phone joined it, the page not open on it yet
    CVNET_SETUP_PAGE = 3,               // the setup page is open on the phone
    CVNET_SETUP_JOINING = 4,            // joining the network picked (ssid)
    CVNET_SETUP_ONLINE = 5,             // online through ssid: setup ends in 10 seconds
    CVNET_SETUP_FAILED = 6,             // the join failed: why (CVNET_WHY_*); the page asks again
};
typedef struct {
    uint8_t phase;                      // CVNET_SETUP_*
    uint8_t why;                        // FAILED: CVNET_WHY_*
    uint8_t phones;                     // phones on setup's network
    char network[33];                   // setup's own network: its name ("ParrotCart-AB12")
    char password[13];                  // and its password (only ever this one comes to the cart)
    char page[24];                      // the setup page's address ("192.168.4.1")
    char ssid[33];                      // JOINING, ONLINE, FAILED: the network being joined
} cvnet_setup_t;
// Setup as the adapter last told it: true while it runs. *s is always
// filled (phase OFF once it has stopped, with the last ssid kept).
bool cvnet_setup(cvnet_setup_t *s);

// Restart the adapter in the RP2350's USB bootloader, for a new firmware
// (cvpico.h, PICO_UF2, writes it). A request: it ends with 0 when the
// adapter has answered; it then leaves the hub and the bootloader's drive
// comes in its place. CVNET_E_OLD if the adapter can't (Parrot Wi-Fi
// 0.1.0: its button, held while it is plugged in, does the same).
int cvnet_bootsel(void);

#ifdef __cplusplus
}
#endif
