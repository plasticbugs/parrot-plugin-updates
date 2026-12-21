# The plugin SDK

These are the libraries you build a plugin for the cart's menu
(`../sdplayer`) with. They cover the parts we had to measure on a real
console, so your plugin gets them right without redoing that work.
`docs/plugins.md` describes the design, and `../nesinfo` is a good
example to copy.

| File | What it is |
|---|---|
| `cvlaunch.h` | The launch and return blocks, 1 KB at `0x2007EC00`. The menu fills in the launch block before it starts a plugin, with the plugin's ID, the file to open and where the menu was. The plugin turns it into a return block, with a note for the menu's bottom line. Its `flags` (firmware 1.18) say whether the menu has the light off (`cvl_light_off()`); `cvkernel.c` and `cvframes.c` then hold the LED's output off (the pin's override). It's header-only and portable. |
| `cvkernel.c/.h` | The console side for a plugin whose ROM is PSG Synth's kernel (`../midihello/midihello.asm`). Core 1 supplies the ROM to the console. This part also has the sound mailbox (`cvk_sound`), VDP write lists (`cvk_list`), the kernel's reports (`cvk_report`) and the power check. On RESET, `cvk_task` gives the console `handoff.asm` during the BIOS's header read, waits for the console to park, writes the return block and reboots into the menu. It's `midihello.c`'s chained build, as a library. |
| `cvscreen.c/.h` | The screen. You draw into a 256x192 canvas (`../midihello/vdp.h`), and the changes go to the console one list at a time (4K at most, `CVS_LIST_MAX`), using the kernel's HELLO / ACK protocol. It's portable. |
| `cvsd.c/.h` | The microSD card on SPI0, driven the same way the menu drives it. `cvsd_open_launched()` mounts the card and opens the launch block's file by its first cluster, with no path lookup. If you call `cvsd_resume()` instead of `cvsd_init()`, the plugin keeps using the card as the menu left it, already started (the card responds to CMD58 the way a started card does). That skips starting the card, which takes 0.1 to 1 s. `../cvplay` does this. If it returns false, start the card with `cvsd_init()`. The file system is `../sdplayer/fsro.h` (FAT16, FAT32 and exFAT, with MBR or GPT). A file opens however many pieces it is in on the card: `fs_lba()` looks up a file of up to 1,024 pieces in a table, and follows the FAT for one in more (one FAT sector read now and then, never while the file has 3,072 clusters or fewer). |
| `cvframes.c/.h` | The console side for a plugin that makes whole pictures on the cart, like the NES and Game Boy plugins. It uses the Game Boy kernel (`coleco/gbcv/kernel/gbkernel.asm`), which runs one command list each TV frame. Core 1 presents it to the console as a MegaCart and gives the console the newest list at the start of each frame (`cvf_publish`). The plugin gets the controller as the kernel read it (`cvf_input`, and controller 2 with `cvf_input2` when built with `cvframes_controller2()`) and the count of TV frames started (`cvf_frames`). The power check and RESET work as in `cvkernel.c`. It's the menu's Game Boy mode, as a library. |
| `cvhome.h` | Back to the menu from the controllers. `cvk_task()` and `cvf_task()` go back when both fire buttons and `*` on controller 1, or Select and Start on a USB pad (`cvpad_held()`), are held for 2 seconds: they write RST 0 over the kernel's NMI vector at `$8021`, so the next vertical blank restarts the BIOS, which core 1 takes as RESET. If no NMI comes in 300 ms, the whole kernel but its `55 AA` becomes RST 0. `cvk_home(false)` / `cvf_home(false)` turns it off. The Mac models (`test/host`) use the same header. |
| `cvpsram.c/.h` | The cart's 8 MB PSRAM, set up the same way as in the menu's Game Boy mode. It runs QPI at clk_sys / 2, mapped through the XIP cache (`CVPSRAM_CACHED`), with an uncached alias for filling it. |
| `cvpad.c/.h` | USB game pads. The USB port becomes a host (TinyUSB, through a powered hub), and up to two pads are read as `gamepad_t` (`gamepad.h`, with buttons named by where they are and sticks from -2048 to 2047). It supports the Switch Pro Controller and pads that act like one (`swpro.c`, which starts them up), plain HID pads (`hidpad.c`, which reads their report descriptor), Xbox pads (`xinput.c`: the Xbox 360 wired and its wireless receiver, the Xbox One and Series, and the original Xbox's on an adapter, through the TinyUSB class driver in `cvpad.c` and `cvpad_xi.h`), and the Switch 2 Pro Controller with a cable (`sw2pro.c`, which sends its start on its vendor interface through a second class driver in `cvpad.c`; TinyUSB 0.21 only). The Switch 2 Pro's C, GL and GR buttons aren't in `gamepad_t`: `cvpad_info()` has them as `extra`. A plugin with TinyUSB class drivers of its own defines `CVPAD_OWN_APP_DRIVERS` and puts `CVPAD_DRIVERS` in its array. A pad reads as at rest from the moment it's mounted, since many send nothing until something on them moves. `cvpad_dirs()` gives the d-pad or the left stick as directions. The TinyUSB configuration is `cvpad_tusb/tusb_config.h`. If you include `cvpad_tinyusb.cmake` before `pico_sdk_import.cmake`, as the NES plugin does, the USB host is `tinyusb/` (TinyUSB 0.21 and later fixes, listed in `tinyusb/VENDORED.md`). The pads' task then runs every millisecond from a timer interrupt and never waits, and `cvpad_get()` latches a button tapped between two calls. Without it, the host is the pico-sdk's TinyUSB 0.18, run from the plugin's loop by `cvpad_task()`. That version sleeps for 450 ms or more whenever a device is plugged in, and it can panic on a late buffer (as NES 0.4.2 did on the console). `cvpad_info()` and `cvpad_set_log()` give what `../padtest/plugin` (PADTEST.CVP) shows on the TV, and `cvpad_task_max_us()` gives the task's longest run so far. The drivers came from `../padtest`, which tests them (`padtest/test/run.sh`). |
| `cvpadtab.c/.h`, `padtable.txt`, `mkpadtable.py` | The pad table: USB pads described as data, so a new pad needs a firmware update rather than a new build of every plugin. The firmware (1.17 and later) has `padtable.txt` built in, as `mkpadtable.py` turns it into a binary, and the launch block tells each plugin where it is in flash (`cvlaunch.h`, `cvt_t`, api 2). `cvpad.c` reads a pad the table has before its own drivers, with the interpreter in `cvpadtab.c` (built at -Os: about 2.6 KB of code; with its part of `cvpad.c`, about 4.7 KB of code and 320 bytes of RAM in a plugin), and falls back to them when the firmware is older, has no table, or the table doesn't check out. An entry matches a VID:PID (and a bcdDevice range and interface if it gives them), starts the pad with sends, waits, delays and calibration reads, and says how its report holds the buttons, the d-pad and the sticks. `padtable.txt` describes its lines. `cvpad_kind()` gives a table pad's entry name, and Pad Test shows it as `T:` and the name. TinyUSB 0.21 only. |
| `cvusb.c/.h` | The USB port, with each feature as a switch. `cvcart_features(target PADS KEYBOARD MOUSE MIDI_IN MIDI_OUT MIDI_TIMED NET)` links only the features you turn on, configures TinyUSB with only those classes (`cvusb_tusb/tusb_config.h`) and sets the `.CVP`'s USES. It covers pads (`cvpad.c`, built with `CVUSB`), keyboards and mice in boot protocol (`cvusb_keys.c`, from the SCUMM plugin's `usbinput.c`), a USB MIDI device with the cart as host (`cvusb_midih.c`, PSG Synth's `midi_host.c` on TinyUSB 0.21), the cart as a MIDI device on a computer (`cvusb_midid.c`, the SCUMM plugin's `usbmidi_dev.c`), MIDI packets in both directions (`cvusb_midi.c`, from PSG Synth's `usbmidi.c`), and a Parrot Wi-Fi adapter's serial port (`cvusb_net.c`, for `cvnet.c/.h`). With host features and MIDI_OUT together, the port tries the computer first and becomes a host if no computer connects, as the SCUMM plugin does. The calls are `cvusb_start()`, `cvusb_task()` and the getters. See "USB features" below. |
| `cvmidiq.c/.h` | MIDI on time. A queue of MIDI messages, each stamped with the time it was meant for and sent a fixed lead after that time from a timer, and a clock that gives each step of a tune the time it was due. Notes made while the loop was busy keep their timing as long as the lead covers the busy stretch. From the SCUMM plugin's `midiq.c` (0.2.21), where it fixed MT-32 music that stumbled when the engine was busy. `cvcart_features(... MIDI_TIMED)` uses it for `cvusb_midi_send_at()`. It's portable, and `test/cvmidiq_test.c` checks it with the sanitizers on. |
| `cvfont.c/.h` | A 6x8 font with lower case, for a canvas: 40 columns in the 240 pixels a TV shows. `cvfont_use()` links it. It's portable. |
| `cvedit.c/.h` | A plain text editor to embed: word wrap, keys from `cvusb.h`, and files on the card (open, and a save that survives a power cut). The host gives it a buffer and a region of the canvas, feeds it keys, and gets an event for the keys it doesn't use (keypad 4, Ctrl+R). The Text Editor plugin (`../textedit`) is a thin wrapper around it. `cvedit_use()` links it. It's portable. |
| `cvinput.h` | Player 1 as a single input. It combines the console's controller (from either kernel's reports) with USB pad 1 when PADS is on, mapped the way the menu maps a pad. It's header-only. |
| `cvplayers.h` | Which player each USB pad is, and the buttons that swap them (Select and R, Select and L), for two-player games. It's a header only. |
| `cvheap.c/.h` | A heap for a plugin that needs `new` and `malloc`, such as an emulator core. `_sbrk` stops below the launch block, so `malloc` returns NULL there instead of overwriting it. `cvcart_plugin(... HEAP)` links it. Call `cvheap_reserve()` before the first `malloc` to take the whole heap from `_sbrk` at once. Otherwise newlib's `malloc` takes it 4 KB at a time and can't use it all the way to the end. `cvheap_largest()` gives the largest block still free (the NES plugin shows it in its note). |
| `cvscale.c/.h` | Scales a picture's pens by 3/4 both ways, for example an arcade game's 224 or 256 lines to the TMS9918's 192. The width and height must be multiples of 4. Of each 4 lines, and then each 4 columns, the 1st and 4th are kept and the 2nd and 3rd become one, so a stroke one pixel wide stays and an edge stays where it was. Pens go in and pens come out (any 8-bit values), and a piece of a picture comes out the way the whole picture would have it there. `cvscale_pick()` and `cvscale_mid()` are the rules, inline, for a plugin with its own loop (Q*bert's). It's portable. `test/cvscale_test.c` checks the rules: `cc -O2 -I. -o $TMPDIR/cvscale_test test/cvscale_test.c cvscale.c` in `sdk/`. |
| `mkpins.py` | Makes `pins.h` (the address and data pin order) from `hw3/pins.py`, for `cvframes.c`. It's the same table the menu uses. |
| `cvplugin.cmake` | The CMake functions `cvkernel_use()` or `cvframes_use()`, `cvcart_features()` (or by hand, `cvsd_use()`, `cvpsram_use()` and `cvpad_use()`), `cvfont_use()` and `cvedit_use()`, and `cvcart_plugin()`, which makes the no_flash binary, packages it and writes the `.CVP`. `CVPAD_SOURCES` names the USB pads' files (`cvpad.c`, `swpro.c`, `sw2pro.c`, `cvpadtab.c`, `hidpad.c`, `xinput.c`), the one list `cvpad_use()` and `cvcart_features(... PADS)` build, at `-Os` with TinyUSB (`CVUSB_OPTIMIZE`). A plugin that names those files itself uses it instead of a list of its own. |
| `cvfserve.S` | The two-sample bus loop. With `cvframes_serve2(target)` after `cvframes_use()`, core 1 serves the frame lists with the games' loop (`cvplay/cvserve.S`, `cvplay/CVSERVE.md`). It never acts on one sample of the pins, and an address that looks like a select doesn't stop the serving. `test/cvframes.sh NEW.elf [OLD.elf]` runs either loop against the kernel's bus cycles. Use it in a new frame plugin: on the console (2026-11-18) it cured The Empire Strikes Back's glitches, and every frame plugin here is built with it. The old loop in `cvframes.c` is still the default, so a plugin that doesn't ask for this one builds as before. |
| `cvclock.c/.h` | The clock. A plugin runs at 150 MHz, or at 200 with `cvcart_plugin(... CLOCK 200)`, which links `cvclock.c` to set the clock before `main()`. `cvclock.h` times the bus loops for the plugin's clock. `CLOCK.md` has what changes at 200 MHz, why it's safe, and how it was checked (`test/clock.sh`, with `test/busloop` and `test/cvkernel_sim.py`). |
| `cvreadme.py` | Converts a plugin's `README.md` into what the cart shows, plain ASCII at 30 columns (`docs/plugins.md`, "The README"). `cvcart_plugin(... README README.md)` runs it through `mkcvp.py --readme`. Run by itself, it prints the text. `test/test_cvreadme.py` checks each rule. |
| `reserve.ld` | Added to a plugin's link to make sure its `.bss` stops below the launch block, because crt0 zeroes `.bss` before `main`. With `cvcart_plugin(... ROOM n)`, it also checks that `n` bytes are left for what the plugin takes when it starts. |

## A plugin

```cmake
include(${CMAKE_CURRENT_LIST_DIR}/../sdk/cvplugin.cmake)    # after pico_sdk_init()
add_executable(nesinfo nesinfo.c nesread.c nesui.c ines.c)
cvkernel_use(nesinfo)
cvsd_use(nesinfo)
cvcart_plugin(nesinfo ID parrotcart.nesinfo NAME "NES Info" VERSION 1.0.0 BY "Parrot Cart"
              HOME /NES OPENS .nes ICON nesinfo_icon.txt FILE_ICON nes_file_icon.txt
              README README.md)
```

```c
#include "cvkernel.h"
#include "cvscreen.h"
#include "cvsd.h"
#include "handoff.h"         // generated by cvkernel_use
#include "rom_image.h"       // generated by cvkernel_use

int main(void) {
    static const cvk_config_t cfg = {rom_image, addr_line, data_bit, handoff_bin, HANDOFF_BIN_LEN};
    cvk_start(&cfg);                        // first: the console is parked, waiting
    const cvl_t *b = cvk_launch();          // the file to open, or NULL
    for (;;) {
        uint32_t t = time_us_32();
        cvk_task(t);                        // every pass: power, and RESET back to the menu
        int k; uint8_t bits;
        while (cvk_report(t, &k, &bits))
            if (k == REPORT_KIND_ACK || k == REPORT_KIND_HELLO)
                cvs_report(&scr, k == REPORT_KIND_HELLO, bits & 31, t);
        // ... the plugin's work, in short steps ...
        size_t n = cvs_update(&scr, draw, ctx, list, sizeof list, t);   // at most every ~20 ms
        if (n) cvk_list(list, n, scr.out_full, scr.seq);
    }
}
```

The console reads everything of this kernel's in its own 8K, so its
cartridge select stays `/8000`: the kernel at `$8000`, the mailbox
(`mailbox.h`) at `$8F00-$8F7F`, the reports at `$8F80-$8FFF` and the list at
`$9000-$9FFF`. A list is 4K at most (`LIST_SIZE`, `CVS_LIST_MAX`), so a whole
screen (about 12.6K) goes as several lists, about 150-170 ms in all. The
mailbox used to be at `$FF00` and the lists at `$A000` up, and each sound
poll and list byte switched the select to `/E000` or `/A000` and back, which
gives stray lines and glitches on a console without the Super Game Module.

A plugin needs to follow these rules:

- Call `cvk_task()` regularly. It drives the data bus only while the
  console is on, and it's what takes the console back to the menu. One
  blocking step, such as starting the card (up to 1.5 s), is fine, but a
  loop that never returns keeps the console from getting back to the
  menu.
- Use `malloc` only with `HEAP`. Without it, the heap would start at the
  end of `.bss` and grow into the launch block, so `cvcart_plugin()`
  fails the build if `malloc` is linked without `HEAP` (`cvheap.h`).
  With `HEAP`, `malloc` returns NULL when it reaches the launch block.
- If the heap is tight, call `cvheap_reserve()` first, and measure. A
  plugin's code is in SRAM too, so every KB you link is a KB less for
  the heap. The USB host takes 26 KB, and newlib's printf, which a single
  stray `fprintf` pulls in, takes 19 KB. The Mac tests use the Mac's
  `malloc`, so they don't show this. `../nes/test/onarm.py` runs a
  plugin's ELF on an emulated M33 with the real `malloc`.
- Keep RAM use below `0x2007EC00`, with the stacks in scratch X and Y
  (the SDK's default). `reserve.ld` checks `.bss`.
- On the card, your plugin can read anything, but it should only write
  in place (`fs_write_sec`), with
  `cvsd_open_launched(..., writable = true, ...)`.
- The file's name comes from the launch block's path, where any character
  outside ASCII is `?`. Open the file by the block's cluster
  (`cvsd_open_launched`) instead of by its path.
- Leave a note (`cvk_note("Saved")`) for the menu's bottom line when the
  plugin goes back. It can be up to 32 characters.
- `cvk_on_exit(fn)` runs fn once on the way back to the menu (RESET, the
  controllers' way back, the console off while the cart has power), with
  core 1 stopped and the console parked. It's for the last save, of what
  changed since the plugin last saved. It has `CVK_EXIT_MS` (3 seconds):
  the watchdog then reboots into the menu, so the menu always comes back.
  It doesn't run when the power goes, so save as you go too.

## USB features: `cvusb`

`../featuretest` (FEATTEST.CVP) is the example, with every feature on and
every input shown on the TV. In CMake, put this before `cvcart_plugin()`:

```cmake
include(${CMAKE_CURRENT_LIST_DIR}/../sdk/cvpad_tinyusb.cmake)   # before pico_sdk_import.cmake
...
cvcart_features(myplugin PADS KEYBOARD MOUSE MIDI_IN MIDI_OUT PSRAM CARD)
cvcart_plugin(myplugin ID you.myplugin NAME "My Plugin" VERSION 0.1.0)   # USES follow the features
```

| Feature | What plugs in | The port | USES | Code |
|---|---|---|---|---|
| `PADS` | up to two game pads, including the Switch Pro Controller (and pads in Switch mode), plain HID pads, Xbox pads and the pads in the firmware's pad table, among them the Switch 2 Pro Controller (firmware 1.17 and later) | host, through a powered hub | usb-host | `cvpad.c`, `swpro.c`, `cvpadtab.c`, `hidpad.c`, `xinput.c` |
| `ONE_PAD` | with `PADS`: one pad slot instead of two, for a game that only ever takes one controller. About 0.7K less RAM | | | |
| `KEYBOARD` | USB keyboards | host | usb-host | `cvusb_keys.c` |
| `MOUSE` | USB mice | host | usb-host | `cvusb_keys.c` |
| `MIDI_IN` | a USB MIDI keyboard, or any class-compliant MIDI device | host | usb-host | `cvusb_midih.c`, `cvusb_midi.c` |
| `MIDI_OUT` | a computer, with the cart as a MIDI device on it, named after the plugin | device | usb-device | `cvusb_midid.c`, `cvusb_midi.c` |
| `MIDI_TIMED` | with `MIDI_IN` or `MIDI_OUT`: MIDI sent on time, from a 1 ms timer (below) | | | `cvmidiq.c` |
| `NET` | a Parrot Wi-Fi adapter (a Pico 2 W running PARROTWIFI.UF2): Wi-Fi status, scan, join, and HTTPS fetches, into a file on the card with `CARD` (`cvnet.h`) | host, through a powered hub | usb-host | `cvusb_net.c`, `cvnet.c` |
| `PICO_UF2` | a UF2 written to a Pico 2 in its USB bootloader on the hub, with no computer: setting up or updating a Parrot Wi-Fi adapter (`cvpico.h`) | host, through a powered hub | usb-host | `cvusb_pico.c`, `cvpico.c` |
| `PSRAM` | | | psram | `cvpsram_use()` |
| `CARD` | | | | `cvsd_use()` |

```c
#include "cvusb.h"

cvusb_start();                          // once, after cvk_start() / cvf_start()
for (;;) {
    cvusb_task();                       // every pass: it never waits
    gamepad_t p;  if (cvusb_pad(0, &p)) ...         // PADS: buttons, sticks -2048..2047
    cvkey_t k;    while (cvusb_key(&k)) ...         // KEYBOARD: usage, mods, ascii, down
    cvmouse_t m;  if (cvusb_mouse(&m)) ...          // MOUSE: dx, dy, wheel, buttons
    uint8_t msg[3]; int n;
    while ((n = cvusb_midi_read(msg)) > 0) ...      // MIDI in, whichever side it came from
    cvusb_midi_send(note_on, 3);                    // MIDI out, likewise
    cvusb_mode();  cvusb_status(&s);                // host, device; what is plugged in
}
```

- Host features make the port a host, and MIDI_OUT makes it a device.
  With both, it starts as a device. If a computer connects within 1.5 s,
  the port stays a device, and anything else (a hub, or nothing) makes it
  a host. If a computer responds but doesn't connect, it's asking its
  user ("Allow accessory to connect?" on a Mac). The port waits up to a
  minute for that (`CVUSB_ASKING`), and `cvusb_host_now()` stops
  waiting. The port picks once, at the start.
- As a host, TinyUSB runs every millisecond from a timer interrupt, as it
  did in `cvpad`, so please don't call `tuh_*` yourself. As a device, it
  runs in `cvusb_task()`.
- Calling a getter for a feature that's off is a build error that names
  the switch (`cvusb.h`, using GCC's `error` attribute).
- Here's what each feature costs, compared with a plugin with none (GCC
  9.2.1, plugins made by the kit's `tools/new-plugin.py`; Code counts
  constants too, and Data counts `.bss`). A plugin runs from RAM, so its
  code uses RAM too. Most of the cost is TinyUSB's host code, which the
  host features share. The SDK builds the USB code with `-Os`
  (`CVUSB_OPTIMIZE` in `cvplugin.cmake`): it runs on core 0 from a 1 ms
  interrupt and doesn't need the speed. `-DCVUSB_OPTIMIZE=` builds it with
  the plugin's own flags, `-O3` in the last column:

  | Features | Code | Data | Code at `-O3` |
  |---|---|---|---|
  | `PADS` | 32.1K | 7.0K | 51.8K |
  | `PADS ONE_PAD` | 31.8K | 6.5K | 50.5K |
  | `KEYBOARD` | 19.4K | 4.3K | 37.8K |
  | `MOUSE` | 18.3K | 4.2K | 35.1K |
  | `MIDI_IN` | 17.5K | 3.9K | 33.0K |
  | `MIDI_OUT` | 11.7K | 6.9K | 14.1K |
  | `PADS MIDI_OUT` | 42.0K | 14.0K | 64.2K |
  | all five | 46.0K | 15.2K | 72.4K |
  | `NET` | 24.7K | 14.6K | 44.6K |
  | `NET`, added to `PADS` | 8.5K | 11.3K | 13.3K |
  | `NET CARD`, added to `CARD` | 25.8K | 15.3K | 46.1K |

  The `NET` rows are for a plugin that calls every `cvnet` function
  (`cvnet_get_file()` with `CARD`). About 10K of their Data is `cvnet`'s
  own buffers.
  `PSRAM` and `CARD` cost only what the plugin calls. Of `PADS`, the pad
  table's reader (firmware 1.17) is about 5 KB of that. The Switch 2 Pro's
  driver isn't in a plugin (below).
- `MIDI_TIMED` sends MIDI on time. `cvusb_midi_send_at(stamp, msg, n)`
  queues a message for the time `stamp` (`time_us_32()`), and a 1 ms
  timer sends it at `stamp` plus the lead set by `cvusb_midi_lead(us)`.
  A plugin whose loop is busy now and then (an emulator's long frame, a
  card read) stamps its notes with the time they were meant for, often
  from a `cvmidi_clock_t` (`cvmidiq.h`), and they go out evenly spaced
  as long as the busy stretch is shorter than the lead. `cvusb_midi_send()`
  stamps with now. When the port is a device, TinyUSB's device work
  moves into that timer too, so `cvusb_task()` doesn't have to run on
  time. When it's a host, the host task sends the queue, and a message
  must fit in 192 bytes.
  `cvusb_midi_late_max()` gives the most any message went out late. The
  queue is `CVUSB_MIDI_OUT_QUEUE` bytes (4096 by default, a power of 2),
  and the switch adds about 0.9K of code. With `MIDI_OUT`, its queue
  takes the place of the untimed one, so the RAM stays about the same.
  With `MIDI_IN` alone, it adds the queue's 4K. Without the switch, none
  of this is built.
- `cvinput.h` combines player 1's inputs for either kernel. USB pad 1
  counts as the console's controller, with the d-pad or stick as the
  stick, B as the left fire button, A as the right, and X and Y as the
  keypad's `*` and `#`.
- `cvplayers.h` says which player each USB pad is in a two-player game.
  Select held and R pressed makes a pad player 2, Select and L player 1.
- `cvpad_use()` and the plugins built with it (NES, SMS, Game Boy, Star
  Wars, the pad test and the menu) work as before, because `cvpad.c`
  built without `CVUSB` is the same code.
- A plugin's pads (`cvpad_use()` or `PADS`) have no Switch 2 Pro driver
  of their own (`sw2pro.c`, about 3K of RAM): firmware 1.17 and later
  has that pad in its pad table, which reads it the same way, so a plugin
  needs firmware 1.17 or later for the Switch 2 Pro. They have room for
  five Xbox interfaces (a wireless receiver's four and one more pad),
  where the menu has six. `cvpad_use(target ONE_PAD)` is
  `ONE_PAD` without `cvusb`, and `cvpad_use(target ALL_DRIVERS)` keeps
  `sw2pro.c` and the six, as the menu, Movies and the pad test have them.

`test/run.sh` tests the readers on the Mac, including keyboard and mouse
reports, pad reports, MIDI in both directions, a MIDI device's
descriptors, `cvinput.h`, `cvplayers.h`, and the timed MIDI queue
(`test/cvmidiq_test.c`), `cvnet.c` against a fake adapter, `cvpico.c`
against fake drives, and TinyUSB's mass storage host with `cvusb_pico.c`
against model drives (`test/msc_test.c`).

### Wi-Fi: `NET`

The adapter is a Raspberry Pi Pico 2 W running PARROTWIFI.UF2 (the
parrot-wifi repository), plugged into the powered hub. It does the Wi-Fi,
the HTTPS and the certificate checks, and keeps the network's password in
its own flash, never on the card. The cart sees a USB serial port and talks
to it in frames (PROTOCOL.md there).

```c
#include "cvnet.h"

cvusb_start();
for (;;) {
    cvusb_task();
    cvnet_poll();                                   // every pass
    if (cvnet_adapter()) ...                        // plugged in and answering
    cvnet_wifi_t w;  cvnet_wifi(&w);                // state, network, signal
    cvnet_scan();  cvnet_join(ssid, password, true);  cvnet_forget();
    cvnet_get(url, fn, ctx, max);                   // the body to fn, in pieces
    cvnet_get_file(url, &fs, "/PLUGINS", "X.CVP.PART", size, sha256);  // with CARD
    int r = cvnet_job(&job);                        // CVNET_BUSY, then 0 or an error
    cvnet_words(r, &job);                           // plain words for the screen
}
```

- One request at a time. Each starts and returns at once; `cvnet_job()`
  says when it has ended.
- `cvnet_get_file()` makes the file at its full size first, writes the
  body into it, then reads it back from the card and checks its SHA-256
  (the RP2350's SHA-256 block) against the body's and the one it was
  given. Any failure deletes the file. Give it a temporary name and
  rename it over the old file only after it succeeds.
- The adapter sends a fetch's body only as fast as the cart takes it (a
  4K window), so a slow card loses nothing.
- In the kit's console model and simulator, a model of the adapter
  stands in for it.
- Parrot Wi-Fi 0.2.0 speaks protocol 2, and `cvnet.c` asks for it, taking
  protocol 1 from an older adapter. Protocol 2 adds `cvnet_setup_start()`
  (the adapter's own Wi-Fi network for a phone, whose sign-in page picks
  the network and takes its password, so it never comes to the cart),
  `cvnet_setup()` to follow it, `cvnet_bootsel()` (restart in the USB
  bootloader, for an update), and `cvnet_adapter_features()`, whose
  `CVNET_FEAT_NO_RADIO` says the Pico is a Pico 2 without Wi-Fi.

### A Pico's firmware from the cart: `PICO_UF2`

A Pico 2 in its USB bootloader is a drive (2E8A:000F) whose INFO_UF2.TXT
says RP2350. `cvpico.c` finds it on the hub, checks that file, and writes a
UF2's blocks to it; the Pico restarts in the new firmware when it has them
all. Online Updater does this with PARROTWIFI.UF2, carried in its own
.CVP, to make a new Pico 2 W an adapter, and to update one after
`cvnet_bootsel()`.

```c
#include "cvpico.h"

cvpico_poll();                                      // every pass
if (cvpico_state() == CVPICO_READY)                 // a Pico 2 bootloader, checked
    cvpico_write(nblocks, read_blocks, ctx);        // the reader gives the UF2's blocks
cvpico_written();                                   // progress
cvpico_words(cvpico_state());                       // plain words for the screen
```

- Nothing else on the hub is written: a drive must be 2E8A:000F and its
  INFO_UF2.TXT must say RP2350 first, and `cvusb_pico.c` refuses writes to
  any other drive as well.
- Only Raspberry Pi's bootloaders (2E8A:000F, 2E8A:0003) are set up as
  drives at all (`tuh_msc_claim_cb()` in `cvusb_pico.c`). A USB stick or a
  card reader is left alone, as without `PICO_UF2`. A hub's card reader
  can stay "not ready" for ever, and while TinyUSB set one up it set up
  nothing else on the hub (Online Updater 0.2.0: `tinyusb/VENDORED.md`).
- `cvpico_usb_list()` lists every device the host has an address for, with
  its VID:PID, its hub port and whether it is set up, and counts the drives
  taken and left alone; `cvnet_link()` has the adapter's side (its port,
  HELLO tries, protocol 1). Online Updater shows them on a hidden page.
- An RP2040 Pico's bootloader (2E8A:0003) is left alone
  (`CVPICO_RP2040`).
- Each block is checked to be a UF2 block for an RP2350 before it goes.
  A reader that checks the file's SHA-256 as it goes can hold back the
  last block (the one that makes the Pico restart) when it doesn't match.
- Pulled out halfway, the Pico keeps its bootloader (Parrot Wi-Fi's image
  has a hash the bootloader checks), so plugging it in again and writing
  again works.

## Pictures made on the cart: `cvframes`

`../nes/plugin` is the example. The console runs the Game Boy kernel,
and each TV frame, the plugin publishes one list for the next frame. The
list format and its costs are in the header of `gbkernel.asm`.

The console sees the kernel at `$8000-$8FFF` and each list at `$9000-$9FFF`,
in the same 8K, and core 1 picks the list's bank by A12. So the console's
cartridge select stays `/8000` while a list runs. A list is 4K at most
(`CVF_LIST_MAX`), and a frame's time holds about 2,600 bytes of one. The
lists used to be at `$C000`. Then every list read switched the select from
`/8000` to `/C000`, and on a console without the Super Game Module that
gave full-screen glitches.

In `CMakeLists.txt`, a new frame plugin should ask for the two-sample bus
loop:

```cmake
cvframes_use(myplugin)
cvframes_serve2(myplugin)    # core 1's bus loop is cvfserve.S
```

`cvframes_serve2()` is recommended. Without it, core 1 runs `cvframes.c`'s
older loop, which acts on one sample of the pins and can hand the console a
wrong byte or take a stray address for RESET. The plugin's code is the same
either way. `cvf_bus_counts()` says what the new loop refused, for the note.
Both loops are timed for the plugin's clock, 150 MHz or 200 with `CLOCK 200`
(`CLOCK.md`).

For a plugin that reads the console's controller 2 (a twin-stick game, say),
add `cvframes_controller2(myplugin)` after `cvframes_serve2()`. The kernel is
then built with `CONTROLLER2`: it reads controller 2 too and reports it at
`$FF80`-`$FFAF`, which costs 179 Z80 cycles at each frame's start (660, not
480), and `cvf_input2()` gives it. It needs the two-sample loop.

Then in `main()`:

```c
#include "cvframes.h"
#include "gbkernel.h"        // generated by cvframes_use
#include "handoff.h"

static const cvf_config_t cfg = {gbkernel_bin, GBKERNEL_BIN_LEN, handoff_bin, HANDOFF_BIN_LEN};
cvf_start(&cfg);
uint32_t seen = 0;
for (;;) {
    cvf_task(time_us_32());
    if (cvf_frames() == seen || cvf_waiting()) continue;
    seen = cvf_frames();                    // a TV frame started: make the next list
    uint8_t joy, fire, key;
    cvf_input(&joy, &fire, &key);
    size_t n = make_list(list, joy, fire, key);
    cvf_publish(list, n);                   // taken at the next frame's start
}
```

- Make each list safe to run twice. If nothing new is published, the
  console runs the last list again. Absolute VRAM writes, registers and
  PSG bytes are safe to repeat, and `nescv` and the menu's `gbcv` stick
  to those.
- If your encoder models VRAM, keep each list until `cvf_publish()` takes
  it, so the model stays in step with the console.
- `cvf_on_exit(fn)` runs fn once on the way back to the menu (on RESET,
  or when the console is switched off), with the console parked. It's a
  good time to write a save, as the Game Boy plugin does with its `.sav`.
  The function can also leave a note. It has `CVF_EXIT_MS` (3 seconds)
  before the watchdog reboots into the menu; each feed of the watchdog
  gives it that again.

`../gbcv/plugin` is the second example. It's the menu's Game Boy mode as
a plugin, with saves on the card and USB pads. Its Mac test runs `gb.c`
unchanged (`test/gb_host.c`), with a disk image as the card and a model
of the console.

## Not here yet

- A display kernel for ScummVM, with a separate Z80 side.
- PSG Synth, the SCUMM plugin and the pad test still have separate USB
  code. Only new plugins use `cvusb`.
- Keyboards and mice in report protocol. Only the boot protocol is read,
  so a keyboard's media keys and a mouse's extra buttons don't come
  through, and the wheel only works if the mouse sends it in its boot
  reports.
- Keyboard layouts other than US. The usage is right, but `ascii` is the
  US key's character.
- MIDI over more than one cable (port) of a device. Cable numbers are
  ignored, and only one MIDI device is read at a time.
- Rumble, and the Xbox pads' headsets. Xbox pads are read only with
  TinyUSB 0.21 (`cvpad_tinyusb.cmake` or `cvcart_features()`).
- Switching the port between host and device after the start, for
  example when a computer is plugged in later.
- `cv_pick_file`, for a plugin to ask the menu for a second file.
