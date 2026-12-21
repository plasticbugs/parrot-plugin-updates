# Features you can turn on

You turn on the features your plugin uses with one line of CMake. Each
feature adds its code, sets up the USB port with only what that feature
needs, and adds its flag to the `.CVP`'s `USES`. Features you don't turn
on add no code to your plugin.

```cmake
cvcart_features(myplugin PADS KEYBOARD MOUSE MIDI_IN MIDI_OUT PSRAM CARD)
```

Put it before `cvcart_plugin()`. `tools/new-plugin.py` writes this line
for you, and puts working code for each feature in `src/main.c` so you
can see it on the TV:

```sh
tools/new-plugin.py                         # asks, a question at a time
tools/new-plugin.py --name "Star Sweeper" --by "Ann" \
    --features pads,keyboard,midi-in --screen text
```

The new plugin leaves out the kit's [`examples/`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/), unless you add
`--examples`. The examples named below are in the kit.

| Feature | What plugs in | The USB port | `USES` |
|---|---|---|---|
| `PADS` | up to two game pads | host | usb-host |
| `KEYBOARD` | a USB keyboard | host | usb-host |
| `MOUSE` | a USB mouse | host | usb-host |
| `MIDI_IN` | a USB MIDI keyboard, or any class-compliant MIDI device | host | usb-host |
| `MIDI_OUT` | a computer, with the cart as a MIDI device on it | device | usb-device |
| `MIDI_TIMED` | nothing (MIDI sent on time, with `MIDI_IN` or `MIDI_OUT`) | | |
| `PSRAM` | nothing (it's the cart's 8 MB PSRAM) | | psram |
| `CARD` | nothing (it's the SD card, for files and saves) | | |
| `NET` | a Parrot Wi-Fi adapter: a Raspberry Pi Pico 2 W running `PARROTWIFI.UF2` | host | usb-host |
| `PICO_UF2` | a Raspberry Pi Pico 2 in its USB bootloader, to put a firmware on it | host | usb-host |

`tools/new-plugin.py --name "Feature Test" --by You --features all`
makes a plugin with every feature turned on and every input shown on the
TV. It's a quick way to try a pad, a hub or a keyboard on the console.

## The USB port: host or device

The cart's USB port works as either a host or a device.

- As a host, it's for `PADS`, `KEYBOARD`, `MOUSE`, `MIDI_IN`, `NET` and `PICO_UF2`. The
  cart can't power what's plugged in, so put a powered USB hub between
  the devices and the cart. A hub can take several devices at once, such
  as two pads, a keyboard, a mouse and a MIDI keyboard together. The SDK
  finds what's already on the hub when the plugin starts, and what's
  plugged in or pulled out while it runs, so a plugin only reads its
  devices. Some hubs never report a change, so it reads every hub's
  ports every 100 ms.
- As a device, it's for `MIDI_OUT`. The cart shows up as a MIDI port on a
  computer, named after the plugin.

If you turn on host features and `MIDI_OUT` together, the port starts as
a device. If a computer connects to the cart within 1.5 seconds, the
port stays a device. Otherwise (with a hub, or with nothing at all), it
becomes a host. A Mac asks its user before it accepts a new MIDI device
("Allow accessory to connect?"). While the Mac is asking, the port waits
for up to a minute, and `cvusb_mode()` returns `CVUSB_ASKING`. Show that
on the screen, and let a button call `cvusb_host_now()` to stop waiting.
The port picks host or device once, at the start.

MIDI works in both directions on whichever MIDI connection there is. As
a device, `cvusb_midi_read()` gets what the computer sends, and
`cvusb_midi_send()` sends to the computer. As a host with `MIDI_IN`, both
talk to the MIDI keyboard.

## The calls

They're all in `sdk/firmware/revc/sdk/cvusb.h`:

```c
#include "cvusb.h"

cvusb_start();                  // once, after cvk_start() or cvf_start()
for (;;) {
    cvusb_task();               // every pass of the loop: it never waits
    ...
}
```

If you call a function for a feature that's turned off, the build fails
with an error that names the feature, such as `turn on KEYBOARD in
cvcart_features()`.

### Game pads: `PADS`

```c
gamepad_t p;
if (cvusb_pad(0, &p)) {         // pad 0 or 1: false if it isn't there (yet)
    p.buttons                   // GP_SOUTH, GP_EAST, GP_UP, GP_L, GP_ZR ... held (gamepad.h)
    p.lx, p.ly, p.rx, p.ry      // the sticks, -2048..2047, y up
}
cvusb_pad_kind(0)               // "SWITCH PRO", "SWITCH 2 PRO", "HID PAD", "XBOX 360", "XBOX ONE" ...: what it is
cvusb_pad_dirs(&p)              // GP_UP GP_DOWN GP_LEFT GP_RIGHT: the d-pad, or the left stick past about 40%
```

Buttons are named by where they are, so `GP_SOUTH` is the bottom face
button (B on a Nintendo pad, A on an Xbox one). The Switch Pro
Controller, the Switch 2 Pro Controller (with a cable, and firmware 1.17
or later), pads in Switch mode, plain HID pads and Xbox pads are
supported. The Switch 2 Pro's C,
GL and GR buttons have no place in `gamepad_t`. On both Switch pads the
player lights show the pad's number. A Switch pad takes a moment to
start after it's plugged in, so `cvusb_pad_kind()` can name it before
`cvusb_pad()` returns it. Other pads read as at rest from the moment
they're found, even if they send nothing until a button is pressed. The
triggers are buttons (`GP_ZL`, `GP_ZR`). On a PS4 pad, Share is
`GP_MINUS` and Options `GP_PLUS`.

These Xbox pads are read:

| Pad | `cvusb_pad_kind()` |
|---|---|
| Xbox 360 wired, and pads that act as one (Logitech F310, F510 and F710 with the switch at X) | `XBOX 360` |
| Xbox 360 wireless pads on Microsoft's receiver, up to the two pads the cart reads | `XBOX 360 WIRELESS` |
| Xbox One and Series pads, wired | `XBOX ONE` |
| the original Xbox's pads, on an adapter to USB | `XBOX` |

On a 360 pad, the ring lights the pad's number. View is `GP_MINUS`,
Menu `GP_PLUS` and the Xbox button `GP_HOME`. Rumble isn't supported.
With the switch at D, Logitech's pads are plain HID pads.

New pads come through the cart's firmware. Firmware 1.17 and later
carries a table of USB pads, and the menu tells each plugin it starts
where the table is. The SDK reads a pad the table has the way the table
says, before its own drivers, which read the rest. So when a pad is added
to the firmware's table, a plugin built on this SDK reads it, with no
work and no new build of its own. `cvusb_pad_kind()` gives the table's
name for it. Under older firmware the SDK's own drivers read every pad,
as they always did. The table's format is in
`sdk/firmware/revc/sdk/padtable.txt`. Its reader came with firmware 1.17
and takes about 5 KB of a `PADS` plugin's RAM (in the costs below).

The Switch 2 Pro Controller is one of the table's pads. A plugin has no
driver of its own for it, which saves about 3 KB of RAM, so under
firmware older than 1.17 a plugin doesn't read that pad. The menu,
Movies and the pad test have its driver built in.

A game that only ever takes one controller can have one pad slot
instead of two, for about 0.7 KB less RAM:

```cmake
cvcart_features(myplugin PADS ONE_PAD CARD)
```

Then `cvusb_pad(0, ...)` is the only pad, and a second pad plugged in
waits until the first is pulled out or switched off. Leave `ONE_PAD`
out of a plugin that reads `cvusb_pad(1, ...)` or uses `cvplayers.h`.

On a console, the cart has been tried with the Switch Pro Controller,
the Switch 2 Pro Controller, a PS4 controller, 8BitDo pads in their
Switch mode, and an Anker hub with a Genesys GL3523 chip. That hub never
reports a change, which is why the SDK reads the ports. With it, a pad
was found when plugged in, when pulled out, and when it was already on
the hub at RESET. The Xbox pads haven't been tried on a console yet.

`cvinput.h` puts USB pad 1 together with the console's controller, for
plugins that want one set of controls. The arcade plugins' keys are in
the Claude skill's porting notes,
`.claude/skills/parrot-cart-plugin/references/porting.md` ("Arcade games").

### The keyboard: `KEYBOARD`

```c
cvkey_t k;
while (cvusb_key(&k)) {         // each key as it goes down and as it comes up
    k.usage                     // the key's USB code: 0x04 is A, 0x28 Enter (HID's usage table)
    k.ascii                     // its character on a US keyboard, 0 for none (the arrows, F1)
    k.mods                      // CVKEY_SHIFT, CVKEY_CTRL, CVKEY_ALT, CVKEY_GUI: held with it
    k.down                      // true: it went down
}
```

The modifier keys come in as keys too (usage 0xE0-0xE7). Up to 32 keys
can be waiting to be read.

### The mouse: `MOUSE`

```c
cvmouse_t m;
if (cvusb_mouse(&m)) {          // false: no mouse
    m.dx, m.dy                  // how far it moved since the last call, y down
    m.wheel                     // the same, for the wheel
    m.buttons                   // 1 left, 2 right, 4 middle
}
```

### MIDI: `MIDI_IN`, `MIDI_OUT`

```c
uint8_t m[3];
int n;
while ((n = cvusb_midi_read(m)) > 0) {      // n bytes: m[0] the status (0x90 note on ... | channel)
    ...
}
const uint8_t note_on[3] = {0x90, 60, 100};
cvusb_midi_send(note_on, 3);    // whole messages (a SysEx too); false: nowhere to send it, or no room now
```

Incoming MIDI includes note, controller, program and pitch messages, the
clock, and the other one-byte messages, but not SysEx. Up to 64 messages
can be waiting, and `cvusb_midi_dropped()` counts any that didn't fit.

### MIDI on time: `MIDI_TIMED`

Music made in your loop comes out bunched up whenever the loop is busy
for a while, like an emulator's long frame or a read from the card. With
`MIDI_TIMED`, each message carries the time it was meant for, and a 1 ms
timer sends it a fixed lead after that time. As long as the busy stretch
is shorter than the lead, the notes go out evenly spaced. The music then
plays that much behind the picture. The SCUMM plugin's MT-32 music works
this way, with a lead of 150 ms.

```cmake
cvcart_features(myplugin MIDI_OUT MIDI_TIMED)
```

```c
#include "cvmidiq.h"                // cvmidi_clock_t

cvusb_midi_lead(150000);            // send everything 150 ms after its time
cvmidi_clock_t clk;
cvmidi_clock_start(&clk, time_us_32(), 10000);   // a step every 10 ms

for (;;) {
    ...
    uint32_t t;
    while (cvmidi_clock_next(&clk, time_us_32(), &t))   // each step that's due, even late ones
        song_step(t);               // which calls cvusb_midi_send_at(t, msg, n)
}
```

In `cvusb_midi_send_at(stamp, msg, n)`, the stamp is a `time_us_32()`
time. A message stamped earlier than the one before it goes out right after
it, so the order stays the same. `cvusb_midi_send()` stamps with the time
now. For a message made outside the steps, like a key press,
`cvmidi_clock_stamp(&clk, now)` gives a stamp that keeps its place among
steps that are running late. `cvusb_midi_late_max()` tells you the most
any message went out late, in microseconds, which shows whether the lead
is long enough.

When the cart is a computer's MIDI device, TinyUSB's device work also
runs from that timer, so `cvusb_task()` doesn't have to be called on
time. When the port is a host, a message must fit in 192 bytes. The
queue holds 4 KB (`CVUSB_MIDI_OUT_QUEUE`), and `MIDI_TIMED` adds about
1 KB of code. `test/midi-timed` is a small plugin that uses it. Its loop
stalls for 80 ms twice, and the notes still go out 50 ms apart.

The queue and the clock are in `cvmidiq.h` by themselves too, for a
plugin that sends MIDI some other way. `cvmidiq_push()` queues a message
from the loop, and a timer sends what's due with `cvmidiq_send()`, or
with `cvmidiq_peek()` and `cvmidiq_pop()` for a sender that takes whole
messages.

### The port

```c
cvusb_mode()                    // CVUSB_HOST, CVUSB_DEVICE, CVUSB_WAITING, CVUSB_ASKING
cvusb_mode_name(cvusb_mode())   // "HOST", "ON A COMPUTER" ...: for the screen
cvusb_status_t s;
cvusb_status(&s);               // s.pads, s.keyboards, s.mice: how many; s.midi: a MIDI connection
```

As a host, the USB work runs every millisecond from a timer interrupt, so
the pads are still read while your plugin is busy. If your plugin uses
these calls, please don't also call TinyUSB's functions (`tuh_*`,
`tud_*`) directly, since `cvusb` is already running TinyUSB for you.

### Player 1: `cvinput.h`

`cvinput.h` combines the console's controller and USB pad 1 into one
player, for either kernel. With `PADS` on, a USB pad works like the
console's controller, the same way it does in the cart's menu. The d-pad
or left stick is the stick, B and A are the fire buttons, and X and Y are
the keypad's `*` and `#`. Without `PADS`, it reads only the console's
controller.

```c
cvin_t in;
cvin_init(&in);
cvin_report(&in, kind, bits);   // the screen kernel: each cvk_report()
cvin_frame(&in, joy, fire, key);    // the frame kernel: each frame's cvf_input()
cvin_update(&in);               // once a step
in.held                         // CVIN_UP, CVIN_FIRE_L ...: down now
in.key                          // 0-9, CVIN_STAR, CVIN_HASH, or -1
cvin_pressed(&in), cvin_key(&in)    // what went down since you last asked
```

### Two players: `cvplayers.h`

In a two-player game, controller 1 and USB pad 1 are player 1, and
controller 2 and USB pad 2 are player 2. `cvplayers.h` also lets people
swap the pads. Hold Select and press R, and that pad is player 2. Hold
Select and press L, and it's player 1. The other pad is the other player.
That way somebody with the only pad can be player 2 while somebody else
has controller 1.

```c
static cvplayers_t players;
uint8_t held[2] = {0, 0};       // what each player holds, in your game's bits
cvf_input(&joy, &fire, &key);   // controller 1 into held[0]
cvf_input2(&joy, &fire, &key);  // controller 2 into held[1]: needs CONTROLLER2
for (int n = 0; n < 2; n++) {
    gamepad_t g;
    if (!cvusb_pad(n, &g)) continue;
    const int who = cvplayers_pad(&players, n, &g);     // 0 or 1
    // g's buttons into held[who]
}
```

The L or R that chose isn't in `g.buttons` until it's let go, so your
plugin can use L and R for something else. If it uses `cvinput.h` for
player 1, set `in.pad = players.swap;` before `cvin_update()`.

Controller 2 needs the frame kernel, built with
`parrotcart_frames(myplugin CONTROLLER2)`.

### The PSRAM: `PSRAM`

```c
if (cvpsram_init()) {           // once, at the start
    CVPSRAM_CACHED[i]           // a uint8_t pointer to all 8 MB
}
```

[`examples/psram`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/psram) has more.

### The card: `CARD`

`cvsd.h` covers the card and its FAT or exFAT file system, reading
files, and writing a file in place. [`examples/sd-card`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/sd-card) lists a folder and
keeps a save file, and [`examples/open-file`](https://github.com/plasticbugs/parrot-plugin-template/tree/main/examples/open-file) reads the file the menu
started the plugin with. A plugin made by `tools/new-plugin.py` keeps its
save in its home folder (`HOME`), or in `/PLUGINS` next to the plugin if
it has no home folder. Its `make_folder()` makes the home folder with
`fs_mkdir()` (`fsro.h`, which comes with `cvsd.h`: include that) when
it isn't on the card yet, a level at a time.
With `--opens .ext --save-beside`, each file it opens gets its own save
next to it instead, with the file's name and `.sav` (`Level 1.swp` saves
to `Level 1.sav`), the way an emulator keeps a game's save beside the
game. Its `save_name_for()` gets the name with `fs_name16()`, which keeps
letters outside ASCII that the launch block's path has as `?`.
With `--opens .ext`, `tools/new-plugin.py` turns `CARD` on even without
saves, and its `src/main.c` opens the file the menu started it with and
shows the file's name and size. That plugin writes nothing, so it doesn't
make its home folder. Use `fs_mkdir()` when it needs one.

#### Saves

A write takes milliseconds, and the console can be switched off at any
moment, which can cut the cart's power too. So:

- Save as you go: when something worth keeping changes (a level done, a
  setting, a pattern edited). For changes that come fast, write a second
  or two after the last one rather than at each.
- To be safe from a power cut in the middle of a write, keep two copies
  with a count and a checksum in each, write over the older one, and at
  the start take the newer one that checks out.
- On the way back to the menu, `cvk_on_exit(fn)` (the screen kernel) or
  `cvf_on_exit(fn)` (the frame kernel) runs fn once, with the console
  parked: after RESET, the controllers' way back, or the console going
  off while the cart still has power. It's for the last changes. It has
  3 seconds (`CVK_EXIT_MS`, `CVF_EXIT_MS`): then the watchdog reboots
  into the menu, without the note if fn hadn't returned, so the menu
  always comes back. It doesn't run when the power goes.

The models run the exit function on the way back too, and fail a plugin
whose exit function runs past its time. A plugin made by
`tools/new-plugin.py` with saves writes its save at the start and in its
`save_on_exit()`.

### Wi-Fi: `NET`

`NET` gets files from the internet through a Parrot Wi-Fi adapter: a
Raspberry Pi Pico 2 W running `PARROTWIFI.UF2` (the parrot-wifi
repository), plugged into the powered hub. The adapter joins the Wi-Fi,
does the HTTPS and checks the certificates. It keeps the network's
password in its own flash, never on the card. With `CARD` too,
`cvnet_get_file()` downloads into a file on the card.

```cmake
cvcart_features(myplugin NET CARD)
```

```c
#include "cvnet.h"

cvusb_start();
for (;;) {
    cvusb_task();
    cvnet_poll();                       // every pass: the adapter's answers
    if (!cvnet_adapter()) ...           // "Plug in the Wi-Fi adapter."
    cvnet_wifi_t w;
    cvnet_wifi(&w);                     // w.state: CVNET_WIFI_ONLINE, ...; w.ssid, w.saved
    cvnet_scan();                       // then cvnet_scan_list(nets, max)
    cvnet_join(ssid, password, true);   // true: the adapter saves it
    cvnet_get(url, fn, ctx, max);       // the body to fn, a piece at a time
    cvnet_get_file(url, &fs, "/PLUGINS", "X.CVP.PART", size, sha256);
    cvnet_job_t job;
    int r = cvnet_job(&job);            // CVNET_BUSY, then 0 or a CVNET_E_ code
    cvnet_words(r, &job);               // plain words for the screen
}
```

- One request runs at a time. Each call returns at once, and
  `cvnet_job()` says when the request has ended and how. `job.got` and
  `job.length` give a download's progress.
- `cvnet_get_file()` makes the file at its full size first, writes the
  body into it, then reads it back from the card and checks its SHA-256
  against the body's and the one you give it. If anything fails, it
  deletes the file. So download to a name of its own, and put the file
  in place only after it succeeded. On FAT16 and FAT32 the card's file
  system makes a file of 256 clusters at most (1 MB with 4K clusters,
  8 MB with the 32K clusters most cards have). A bigger file fails with
  `CVNET_E_FULL`. exFAT has no such limit.
- The adapter sends a body only as fast as the plugin takes it, so a slow
  card loses nothing.
- If the adapter is pulled out, the request ends with `CVNET_E_LOST`, and
  `cvnet_adapter()` is true again when it's back.
- The adapter follows redirects (never from https to http) and checks
  certificates against the roots built into it. It has no clock, so a
  certificate that expired before the adapter's firmware was built is
  refused, and the start dates aren't checked.

The Updates app (parrot-plugin-updates) uses all of it: the Wi-Fi setup
screen, the registry, and downloads that survive a pulled cable or a
power cut.

Parrot Wi-Fi 0.2.0 and later speak protocol 2, which `cvnet.c` asks for
(an older adapter gets protocol 1, and the calls below end with
`CVNET_E_OLD`):

```c
cvnet_adapter_features();               // CVNET_FEAT_SETUP, CVNET_FEAT_BOOTSEL, CVNET_FEAT_NO_RADIO
cvnet_setup_start();                    // the adapter's own Wi-Fi network, for a phone
cvnet_setup_t su;
cvnet_setup(&su);                       // su.network, su.password: show them, and a QR code
                                        // su.phase: WAITING, PHONE, PAGE, JOINING, ONLINE, FAILED
cvnet_setup_stop();
cvnet_bootsel();                        // the adapter restarts in its USB bootloader
```

- Setup mode is how a person picks the network from a phone. The phone
  joins the adapter's network (the QR code `WIFI:T:WPA;S:<network>;P:<password>;;`
  does it), its sign-in page opens by itself, and the person picks the
  network and types its password there. That password goes to the
  adapter and nowhere else. The plugin follows along with
  `cvnet_setup()`. Setup stops 10 seconds after the adapter is online.
- `CVNET_FEAT_NO_RADIO`: the Pico is a Pico 2, not a Pico 2 W. Say that
  a Pico 2 W is needed.

### A Pico's firmware: `PICO_UF2`

`PICO_UF2` writes a UF2 to a Raspberry Pi Pico 2 in its USB bootloader
on the hub, with no computer. It is how Online Updater makes a new Pico
2 W into a Wi-Fi adapter, and updates one after `cvnet_bootsel()`.

```cmake
cvcart_features(myplugin PICO_UF2 NET CARD)
```

```c
#include "cvpico.h"

cvpico_poll();                          // every pass
if (cvpico_state() == CVPICO_READY)     // a Pico 2's bootloader, checked
    cvpico_write(nblocks, reader, ctx); // reader(ctx, first, count, buf): the UF2's blocks
cvpico_written();                       // blocks written so far
cvpico_words(cvpico_state());           // plain words for the screen
```

- Nothing else is written to. The drive must be Raspberry Pi's RP2350
  bootloader (2E8A:000F) and its INFO_UF2.TXT must say RP2350. A USB
  stick on the hub isn't touched, and an RP2040 Pico is left alone
  (`CVPICO_RP2040`).
- Each block is checked to be a UF2 block for an RP2350 before it goes.
  A reader can return false to stop (hold back the last block if the
  file's SHA-256 didn't match: the Pico only restarts when it has them all).
- `CVPICO_LOST`: the Pico was pulled out partway. It stays in its
  bootloader, so plug it in again, `cvpico_again()`, and write again.

## What it costs

A plugin runs from the cart's RAM, which is about 500 KB, so its code
uses RAM too. Here's what each feature adds to a plugin with no features
(GCC 9.2.1; code includes constants, data includes `.bss`):

| Features | Code | Data |
|---|---|---|
| `PADS` | 32.1K | 7.0K |
| `PADS ONE_PAD` | 31.8K | 6.5K |
| `KEYBOARD` | 19.4K | 4.3K |
| `MOUSE` | 18.3K | 4.2K |
| `MIDI_IN` | 17.5K | 3.9K |
| `MIDI_OUT` | 11.7K | 6.9K |
| `PADS MIDI_OUT` | 42.0K | 14.0K |
| all five USB features | 46.0K | 15.2K |
| `NET` | 24.7K | 14.6K |
| `NET`, added to `PADS` | 8.5K | 11.3K |
| `NET CARD`, added to `CARD` | 25.8K | 15.3K |

Most of that is the USB host code, which the host features share, so
each one after the first adds only a few KB. The SDK builds its USB code
for size (`-Os`), since it runs from a 1 ms interrupt on core 0; at the
plugin's own `-O3` it would take about half as much again
(`sdk/firmware/revc/sdk/README.md`). `PSRAM` and `CARD` only cost what
your plugin calls.

## Trying it on a Mac

`test/run.sh` builds your plugin's code for the Mac and runs it against a
model of the console and the USB port. It reads `cvcart_features()` from
`CMakeLists.txt`, and its script can plug in devices (docs/testing.md):

| Script | What happens |
|---|---|
| `pad=south+left`, `lstick=1500,-900`, `rstick=0,2047`, `pad=off` | a game pad |
| `pad2=east`, `lstick2=...`, `rstick2=...` | a second game pad |
| `padkind=hid`, `pad2kind=hid` | a pad that isn't a Switch Pro Controller (`switch` is one) |
| `keydown=04`, `keyup=04`, `mods=02` | a keyboard, by USB code (`E0` to `E7` are the modifiers) |
| `mouse=40,20,1,1` | a mouse, with dx, dy, buttons and wheel |
| `midiin=90,3C,64` | MIDI coming in |
| `computer=0`, `computer=ask` | no computer on the port, or one that asks its user first |
| `net=off`, `net=on` | the Wi-Fi adapter pulled out, and plugged in again |
| `pico=boot`, `pico=wrong`, `pico=rp2040`, `pico=off` | a Pico in its USB bootloader (`PICO_UF2`), a drive that isn't one, an RP2040, or none |
| `stick=on`, `stick=off` | a USB stick, which nothing may write to |

For `NET`, a model of the adapter stands in for it (`test/wifi`, its
README says how): `PC_NET=net.sock` connects the console's model to it.
Its Wi-Fi networks are pretend ones, and it fetches from your computer,
only from 127.0.0.1 unless you allow a host. `--map` points a site's URLs
at a local copy of it.

The simulator (docs/simulator.md) reads `cvcart_features()` too, and
gives the plugin your computer's game pads, keyboard, mouse and MIDI
ports, and the adapter's model with `PC_NET`.

The model can't check real devices, a real hub or a real computer, so
try those on a console.

## Not here yet

- `tools/new-plugin.py` has no `net` feature yet. Add `NET` to
  `cvcart_features()` by hand, and the calls above to the loop.
- More than one Wi-Fi adapter, or uploads (`NET` only fetches).

- Keyboards and mice in report protocol. They're read in the simpler
  boot protocol, so a keyboard's media keys and a mouse's extra buttons
  don't come through.
- Keyboard layouts other than US. `usage` is right, but `ascii` is the
  character of the US key.
- MIDI on more than one cable (port) of a device, or from more than one
  MIDI device at a time.
- Switching the port between host and device after the start, for
  example when a computer is plugged in later.
- A DualShock 4's right stick. A pad's right stick is read from its Rx
  and Ry when it has them, and from Z and Rz otherwise. A DualShock 4 has
  both, with its triggers on Rx and Ry, so its right stick reads as its
  triggers.
