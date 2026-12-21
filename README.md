# Online Updater

Updates the plugins on your SD card over Wi-Fi. It also gets new
plugins, and new cart firmware for the menu to install.

You need a Parrot Wi-Fi adapter: a Raspberry Pi Pico 2 W running
PARROTWIFI.UF2, plugged into a powered USB hub on the cart.

## Controls

- Stick: move up and down the list
- Fire: tick or untick a plugin
- #: update what's ticked
- 1: Wi-Fi setup
- 2: check again
- RESET, or both fire buttons and \* held for 2 seconds: back to the menu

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
- Each download is checked before it replaces anything. If the cable
  comes out or the power goes off, you keep the old plugin, and the updater
  finishes the job the next time it starts.
- Plugins you made or got elsewhere are left alone.
- New firmware goes on the card as PARROTCART.UF2. Press RESET and the
  menu installs it.
- On a FAT32 card, a file can be 8 MB at most with the usual 32 KB
  clusters. Every plugin fits.

## Credits

- Parrot Cart plugin template and SDK, by the Parrot Cart contributors,
  MIT: <https://github.com/plasticbugs/parrot-plugin-template>
- TinyUSB, by Ha Thach and contributors, MIT:
  <https://github.com/hathach/tinyusb>
- Raspberry Pi Pico SDK, BSD 3-Clause:
  <https://github.com/raspberrypi/pico-sdk>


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

## How it works

`src/main.c` has the screens, `src/card.c` reads the card's plugins and
puts new ones in place, `src/reg.c` reads the site's `registry.json` and
`firmware.json` and makes the lists the way the site's Update page does.
The SDK's `cvnet.h` (`cvcart_features(... NET)`) talks to the adapter.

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

```sh
PLUGINS_REPO=../parrot-cart-plugins sh test/e2e/test.sh
```
