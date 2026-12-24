# Online Updater

Updates the plugins on your SD card over Wi-Fi. It also gets new
plugins, and new cart firmware for the menu to install.

You need a Wi-Fi adapter: a Raspberry Pi Pico 2 W, plugged into a
powered USB hub on the cart. Online Updater sets it up. No computer is
needed.

## Setting up the adapter

1. Plug a new Pico 2 W into the hub. A new one starts ready for
   firmware. If yours doesn't, hold its button while you plug it in.
2. Online Updater asks "Set up this Pico as your Wi-Fi adapter?". Pick
   "Yes, set it up". It takes less than a minute.
3. Wi-Fi setup comes up. Scan the code on the TV with your phone's
   camera, or join the network it shows with the password under it. A
   page opens on the phone. Pick your network there and type its
   password. The TV follows along. Or press 1 and pick your network on
   the TV.
   If the page doesn't open (an iPhone that joined from its camera
   doesn't open it), the code on the TV changes. Scan it again, or tap
   the ParrotCart network in your phone's Wi-Fi settings.

A Pico 2 with no Wi-Fi chip won't work, and the TV says so. So won't an
older Pico. It has to be a Pico 2 W.

When the adapter has older firmware than the one Online Updater carries,
Home shows both versions beside "Wi-Fi adapter". Pick "Update adapter" on
the Wi-Fi page, or press 4 from any page. The adapter keeps your network.

## The pages

The stick's left and right go from page to page. Up and down move, and
fire picks what's yellow.

- Home: what's out of date, and "Update all". Under it are your plugins,
  the cart's firmware, the Wi-Fi adapter and your network. Pick one to go
  to its page.
- Plugins: every plugin, the ones with updates ticked. Tick any new ones
  you'd like, then go back up to "Install".
- Cart: the cart's firmware, yours and the newest.
- Wi-Fi: your network and the adapter.
- Help: what the app does, and the buttons.

## Controls

- Stick: left and right change the page, up and down move
- Fire: pick a button, or tick a plugin
- #: install what's ticked, from any page
- \*: the next group in the list of plugins
- 0: back to Home
- 1: Wi-Fi setup
- 2: check again
- 4: update the Wi-Fi adapter, when there's a newer version
- RESET, or both fire buttons and \* held for 2 seconds: back to the menu

A USB keyboard's arrows, Enter, Esc and numbers work too.

On the setup screen with the code:

- 1: pick your network on the TV instead
- 2: start the setup network again, if it stopped
- 0: back

On the Wi-Fi screen:

- Stick and fire: pick your network
- 2: look for networks again
- 3: forget the saved network
- 0: back

For the password, pick letters on the TV with the stick and fire, or
type on a USB keyboard on the hub. \* deletes a letter, # joins, 0 goes
back.

## Good to know

- The adapter keeps your Wi-Fi password. It never goes on the SD card.
  The setup network gets a new password each time.
- Each download is checked before it replaces anything. If the cable
  comes out or the power goes off, you keep the old plugin, and the updater
  finishes the job the next time it starts.
- Plugins you made or got elsewhere are left alone.
- New firmware goes on the card as PARROTCART.UF2. Press RESET and the
  menu installs it.
- On a FAT32 card, a file can be 8 MB at most with the usual 32 KB
  clusters. Every plugin fits.
- The adapter's firmware, Parrot Wi-Fi 0.2.4, is inside UPDATES.CVP.
  That makes the file about 1.1 MB.
- Online Updater only writes to a Pico waiting for firmware. A USB stick
  or a card reader on the hub is never touched.
- Key 9 shows what the cart sees on the USB hub. 9 again goes back.

## Credits

- Parrot Cart plugin template and SDK, by the Parrot Cart contributors,
  MIT: <https://github.com/plasticbugs/parrot-plugin-template>
- TinyUSB, by Ha Thach and contributors, MIT:
  <https://github.com/hathach/tinyusb>
- Raspberry Pi Pico SDK, BSD 3-Clause:
  <https://github.com/raspberrypi/pico-sdk>
- The QR code is Online Updater's own, MIT, made from the QR code
  standard (ISO/IEC 18004).
- Parrot Wi-Fi 0.2.4, the adapter's firmware, by the Parrot Cart
  contributors, MIT. It is built with the Pico SDK (BSD 3-Clause, (c)
  Raspberry Pi), TinyUSB (MIT, (c) hathach), cyw43-driver (Raspberry Pi's
  licence for its chips, (c) George Robotics), lwIP (BSD 3-Clause, (c)
  Swedish Institute of Computer Science), Mbed TLS (Apache 2.0, (c) the
  Mbed TLS Contributors), and pico-examples' dhcpserver (MIT, (c) Damien
  P. George) and dnsserver (BSD 3-Clause, (c) Raspberry Pi). The licence
  texts are in pico/NOTICES.txt in the source.


Source: <https://github.com/plasticbugs/parrot-plugin-updates>

## License

MIT. See LICENSE. THIRD-PARTY.md lists the parts that came from other
projects.

## Building

```sh
cmake -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk
ninja -C build
```

That makes `build/UPDATES.CVP`. It goes in `/PLUGINS` on the card.

The build puts `pico/PARROTWIFI.UF2` (Parrot Wi-Fi 0.2.4) at the end of
`UPDATES.CVP`, on a 512-byte boundary, with `pico/uf2.py append`. The
cart's menu copies only the plugin's image to flash, so the firmware
costs card space and download size, not flash. `src/firmware.h` has its
size and SHA-256, and the build stops if it doesn't match the file. To
carry a new Parrot Wi-Fi, copy its `build/PARROTWIFI.UF2` into `pico/`
and run `python3 pico/uf2.py header pico/PARROTWIFI.UF2 VERSION src/firmware.h`
with its version (`0.2.4`).

## How it works

`src/main.c` has the screens, `src/ui.c` the pieces they're drawn with
(text in three sizes, panels, buttons, bars, pictures), `src/card.c` reads the card's plugins and
puts new ones in place, `src/reg.c` reads the site's `registry.json` and
`firmware.json` and makes the lists the way the site's Update page does.
The SDK's `cvnet.h` (`cvcart_features(... NET)`) talks to the adapter.

A page is a function that draws the whole of itself. It runs every 20 ms
with no canvas, for a sum of what it would draw, and draws for real only
when the sum is new, so a page that isn't changing takes 0.1 ms and a new
one about 5 (`tools/armcount`). What's filled starts and ends on 8-pixel
columns, for the VDP's two colours in 8 pixels. The parrot is the cart
menu's own mark: four sprites at the top right, where the menu has it, and
4 times the size on Home and Help. Help's version is `VERSION` in
`src/main.c`, and the build stops if it isn't `CMakeLists.txt`'s.

New plugins go in the folder that `registry.json`'s `card_folders` gives
the first of their tags (`/PLUGINS/ARCADE` for arcade games,
`/PLUGINS/SYSTEMS` for consoles and computers), or `/PLUGINS`. A
registry without `card_folders` gets the same table, built in. An update
stays where the old plugin is.

Setting up a Pico: the SDK's `cvpico.h` (`PICO_UF2`) finds a Pico in its
USB bootloader (2E8A:000F, and its `INFO_UF2.TXT` says RP2350) and
writes UF2 blocks to it. Nothing else on the hub is ever written to, and
only Raspberry Pi's bootloaders are set up as drives at all: a hub's card
reader can stay "not ready" for ever, and the cart's USB sets up one
device at a time, so 0.2.0 found nothing after one (fixed in 0.2.1). The
app finds its own file on the card, checks the firmware's SHA-256, then
writes it with a progress bar. Only the blocks of the Arm image below
the flash's last 4 KB are written (`src/uf2pick.c`): Parrot Wi-Fi keeps
the saved network there, and an RP2350 A2's bootloader writes the Pico
SDK's RP2350-E10 block (absolute family, at 0x10FFFF00) into that sector
too, so up to 0.2.2 every update forgot the network. 0.2.3 is built
without that block. A Parrot Wi-Fi with BOOTSEL (0.2.0 and up) restarts
into its bootloader when asked. Older ones need the button.
Wi-Fi setup by phone is the adapter's own network and page. The app
shows its name, password and a QR code (`src/qr.c`) and follows along.
Once a phone is on the network and the page isn't open on it (phase
PHONE), the code is the page's address instead: iOS doesn't open the
page by itself after a join from the camera's QR code (it does once the
Wi-Fi page in Settings is opened), and the camera is still pointing at
the TV.

Key 9 opens a page that isn't in the help lines: each USB device with an
address (VID:PID, hub and port, set up or not), the drives set up and
left alone, the adapter's serial port and HELLO, and the Pico's state
(`cvpico_usb_list()`, `cvnet_link()`).

A download goes into `NAME.CVP.PART` and is checked against the
registry's size and SHA-256. Then a small mark file, `NAME.CVP.OK`, says
what the new file must be, and the new plugin is copied over the old
one with its first sector last. If the power goes in the middle, the
next start finds the mark and finishes. `src/card.h` has the steps.

## Tests

`test/e2e/test.sh` runs the app on the kit's model of the console, with
the adapter's model and a local copy of the plugins site, on card images
with old versions, a plugin twice, test builds, damaged files, a
download cut off halfway, a file with the wrong SHA-256, a pulled cable,
and the power cut after every card write of an update. It needs the
plugins site's repository (`PLUGINS_REPO`). The adapter's model is in
`test/wifi`.

The adapter's tests there: a new Pico set up, a phone on setup's page
(`test/e2e/phone.py`), an iPhone that joined from its camera and opened
no page, so the TV's code becomes the page's address
(`test/e2e/probe.py`), the Pico pulled halfway, a drive that isn't a
Pico 2, damaged firmware on the card, a Pico 2 with no Wi-Fi, an old
adapter updated through BOOTSEL with its saved network kept (the
bootloader's model erases it, as an A2 chip does, if a block lands in
its flash), one updated with its button, and keys 4, 0, 2 and 1 pressed
while the list downloads. `pages` goes through the five pages and installs
the cart's firmware alone from the Cart page.

```sh
PLUGINS_REPO=../parrot-cart-plugins sh test/e2e/test.sh
```

`test/run.sh` has the quicker ones: `updates-drives` (a USB stick and a
drive that isn't a Pico 2, neither written to), `qr` (the QR codes read
back by macOS), `reg` (where new plugins go), `words` (every text put
together from parts, the adapter's reasons, a network's name, counts,
versions, fits the rows it has on the screen, and every page in every
state with the longest names) and `uf2` (which blocks of
a UF2 go to a Pico).
