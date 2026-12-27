# What in this repository came from elsewhere

The plugin's code is MIT (`LICENSE`). The plugin template it started from
(its build files, `lib/`, `test/`, `tools/`, `docs/` and workflows) and
the copy of the cart's SDK in `sdk/` are by the Parrot Cart contributors,
under the MIT license below. These parts came from other projects and keep
their original licenses:

| Where | What | License |
|---|---|---|
| `sdk/firmware/revc/sdk/tinyusb/` | [TinyUSB](https://github.com/hathach/tinyusb) (Ha Thach and contributors), with the cart's fixes, listed in its `VENDORED.md` | MIT (`sdk/firmware/revc/sdk/tinyusb/LICENSE`) |
| `sdk/firmware/revc/sdk/xinput.c`, `xinput.h` and the Xbox pads' driver in `cvpad.c` | ported from [OGX-Mini](https://github.com/wiredopposite/OGX-Mini)'s wired host drivers (Copyright (c) 2024 wiredOpposite, (c) 2024 OpenStickCommunity, (c) 2021 Jason Skuby, (c) 2020 Ryan Wendland), in C | MIT (in `xinput.c`) |
| `sdk/firmware/revc/sdk/sw2pro.c`, `sw2pro.h` | the Switch 2 Pro Controller's start, flash addresses, calibration and report layout, from [SDL](https://github.com/libsdl-org/SDL)'s `src/joystick/hidapi/SDL_hidapi_switch2.c` (Copyright (C) 1997-2026 Sam Lantinga; its Switch 2 code contributed by Valve Corporation), written again in C for the cart | zlib (in `sw2pro.c`) |
| `sdk/firmware/revc/midihello/tinyusb_fix/hub.c` | TinyUSB 0.18's hub driver with one fix (used only when a plugin builds against the pico-sdk's TinyUSB) | MIT (its header) |
| `sim/third_party/rtmidi/` | [RtMidi](https://github.com/thestk/rtmidi) 6.1.0 (Gary P. Scavone and contributors), unchanged, listed in its `VENDORED.md`: the simulator's MIDI ports | MIT-style (`sim/third_party/rtmidi/LICENSE`) |
| `lua/vendor/lua-5.4.8/` | [Lua](https://www.lua.org) 5.4.8 (Roberto Ierusalimschy, Luiz Henrique de Figueiredo and Waldemar Celes, PUC-Rio), with two lines of `luaconf.h` changed, listed in its `VENDORED.md`: the Lua plugin's language | MIT (`lua/vendor/lua-5.4.8/LICENSE`) |
| `lib/z80/` | the Z80, from [MAME](https://github.com/mamedev/mame) 0.288's `src/devices/cpu/z80` (`z80.cpp`, `z80.h`, `z80.lst`; Juergen Buchmueller, Andrei I. Holub), in C | BSD 3-Clause (`lib/z80/LICENSE`) |
| `lib/sched/` | MAME 0.288's scheduler, from `src/emu/schedule.cpp` and `src/emu/diexec.cpp` (Aaron Giles), in C | BSD 3-Clause (`lib/sched/LICENSE`) |
| `lib/mcs48/` | the 8035 (MCS-48), from MAME 0.288's `src/devices/cpu/mcs48/mcs48.cpp` (Dan Boris, Mirko Buffoni, Aaron Giles, Couriersud), in C | BSD 3-Clause (`lib/mcs48/LICENSE`) |
| `lib/mb88/` | the Fujitsu MB88xx MCUs, from MAME 0.288's `src/devices/cpu/mb88xx/mb88xx.cpp` (Ernesto Corvi), in C | BSD 3-Clause (`lib/mb88/LICENSE`) |
| `lib/namco/` | Namco's 06XX, 51XX, 53XX and 54XX, from MAME 0.288's `src/mame/namco/namco06.cpp`, `namco51.cpp` (Mike Harris, Aaron Giles), `namco53.cpp` and `namco54.cpp` (Aaron Giles), in C; `proof/board.c` from `galaga.cpp` (Nicola Salmoria) | BSD 3-Clause (`lib/namco/LICENSE`) |
| `lib/er2055/` | the GI ER-2055 EAROM, from MAME 0.288's `src/devices/machine/er2055.cpp` (Aaron Giles), in C | BSD 3-Clause (`lib/er2055/LICENSE`) |
| `lib/sp0250/` | the SP0250 speech chip, from MAME 0.288's `src/devices/sound/sp0250.cpp` (Olivier Galibert), in C | BSD 3-Clause (`lib/sp0250/LICENSE`) |
| `lib/ay8910/` | the AY-3-8910 and YM2149, from MAME 0.288's `src/devices/sound/ay8910.cpp` (Couriersud), in C | BSD 3-Clause (`lib/ay8910/LICENSE`) |
| `lib/wsg/` | Namco's wavetable sound chips (the 3-voice WSG, the 15XX and the CUS30), from MAME 0.288's `src/devices/sound/namco.cpp` (Nicola Salmoria, Aaron Giles), in C | BSD 3-Clause (`lib/wsg/LICENSE`) |
| `lib/resnet/` | the resistor-network colour weights, from MAME 0.288's `src/emu/video/resnet.cpp` and `resnet.h` (Couriersud), in C | BSD 3-Clause (`lib/resnet/LICENSE`) |
| `lib/m6809/` | the 6809, from MAME 0.288's `src/devices/cpu/m6809` (`m6809.cpp`, `m6809.h`, `m6809inl.h`, `base6x09.lst`, `m6809.lst`; Nathan Woods), in C | BSD 3-Clause (`lib/m6809/LICENSE`) |
| `lib/m6800/` | the 6800, 6802 and 6808, from MAME 0.288's `src/devices/cpu/m6800` (`m6800.cpp`, `m6800.h`, `6800ops.hxx`; Aaron Giles), in C | BSD 3-Clause (`lib/m6800/LICENSE`) |
| `lib/m6502/` | the NMOS 6502, from MAME 0.288's `src/devices/cpu/m6502` (`m6502.cpp`, `m6502.h`, `om6502.lst`, `dm6502.lst`; Olivier Galibert), in C; its proof board (`proof/`) has Asteroids Deluxe's machine from `src/mame/atari/asteroid.cpp` (Brad Oliver, Bernd Wiebelt, Allard van der Bas), its EAROM from `src/devices/machine/er2055.cpp` (Aaron Giles) and its sound from `asteroid_a.cpp` (K.Wilkins) | BSD 3-Clause (`lib/m6502/LICENSE`) |
| `lib/pokey/` | Atari's POKEY, from MAME 0.288's `src/devices/sound/pokey.cpp` (Brad Oliver, Eric Smith, Juergen Buchmueller), in C | BSD 3-Clause (`lib/pokey/LICENSE`) |
| `lib/avgdvg/` | Atari's vector generators (the DVG and the AVGs), from MAME 0.288's `src/devices/video/avgdvg.cpp` (Mathis Rosenhauer), in C, and `vgdraw.c`'s lines from [parrot-plugin-starwars](https://github.com/plasticbugs/parrot-plugin-starwars) (the Parrot Cart contributors, BSD 3-Clause) | BSD 3-Clause (`lib/avgdvg/LICENSE`) |
| `lib/discrete/` | some of MAME 0.288's discrete sound nodes, from `src/devices/sound/disc_flt.hxx`, `disc_wav.hxx`, `disc_mth.hxx` and `disc_inp.hxx` (K.Wilkins, Couriersud, Derrick Renaud, Frank Palazzolo), in C | BSD 3-Clause (`lib/discrete/LICENSE`) |
| `lib/nescv/` | the NES plugin's picture encoder, from [parrot-plugin-nes](https://github.com/plasticbugs/parrot-plugin-nes) (dfd06f5, the Parrot Cart contributors), with the Neo Geo Pocket Color plugin's additions (a band over some columns, `NESCV_FAST_KEYS`, pixels that are colours already) | LGPL 2.1 (`lib/nescv/LICENSE`) |
| `lib/tms9918/` | the MSX plugin's TMS9918A and its mirror on the console, from [parrot-plugin-msx](https://github.com/plasticbugs/parrot-plugin-msx) (1909886, `src/tms.c` and `src/mirror.c`, the Parrot Cart contributors), made general for any machine with the chip | MIT (each file's header); the MSX plugin as a whole is GPL-3.0 |
| `lib/ay2sn/` | the MSX plugin's sound on the console's SN76489, from [parrot-plugin-msx](https://github.com/plasticbugs/parrot-plugin-msx) (1909886, `src/sound.c`, the Parrot Cart contributors), made general for any AY, SCC or SN76489 | MIT (each file's header); the MSX plugin as a whole is GPL-3.0 |
| `test/wifi/model/` | the Parrot Wi-Fi adapter's code, its page for Transmit Files and its model for this computer, from parrot-wifi (9e75ff1 on its print branch, Parrot Wi-Fi 0.5.0, the Parrot Cart contributors). The model is built with mbedTLS (Apache 2.0) when it is installed; the repository doesn't include it | MIT (`test/wifi/model/LICENSE`) |
| `pico/PARROTWIFI.UF2` | Parrot Wi-Fi 0.5.0, the adapter's firmware, built from parrot-wifi (9e75ff1, the Parrot Cart contributors) and carried at the end of `UPDATES.CVP` (`pico/uf2.py`). It contains the Raspberry Pi Pico SDK, TinyUSB, cyw43-driver with the CYW43439's firmware, lwIP, Mbed TLS, and pico-examples' dhcpserver (from MicroPython) and dnsserver | Parrot Wi-Fi: MIT. The parts: BSD 3-Clause, MIT, Raspberry Pi's cyw43 licence, BSD 3-Clause, Apache 2.0, MIT and BSD 3-Clause, each text in `pico/NOTICES.txt` |
| `cmake/pico_sdk_import.cmake` | from the [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk) | BSD 3-Clause |
| `tools/licenses/GPL-2.0.txt`, `GPL-3.0.txt`, `LGPL-2.1.txt` | the GNU licenses, as the [Free Software Foundation](https://www.gnu.org/licenses/) publishes them | verbatim copies, as each text allows |
| `tools/licenses/Apache-2.0.txt` | the Apache License 2.0, as the [Apache Software Foundation](https://www.apache.org/licenses/) publishes it | verbatim copy |

A plugin built with one of `lib/`'s MAME cores contains MAME's code, so
credit MAME and the core's copyright holders in its README. A plugin
built with `lib/nescv/` contains LGPL code: credit it, and link to the
plugin's source as `docs/release-checklist.md` says. A built
plugin also contains the Raspberry Pi Pico SDK's runtime (BSD
3-Clause) and, if it uses USB, TinyUSB (MIT). Say so in your plugin's
credits (`docs/release-checklist.md`). A plugin written in Lua (`docs/lua.md`)
also contains Lua (MIT).

The 8x8 screen font's letter shapes come from the 1982 arcade game Mr. Do!

`src/qr.c`, the Wi-Fi setup screen's QR code, is Online Updater's own
(MIT), written from the QR code standard (ISO/IEC 18004).

## The plugin template's license

```
MIT License

Copyright (c) 2026 Parrot Cart contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
