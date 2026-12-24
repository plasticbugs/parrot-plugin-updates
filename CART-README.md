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

MIT. Source: <https://github.com/plasticbugs/parrot-plugin-updates>
