# Known limits, and what to do instead

| Limit | Why | Instead |
|---|---|---|
| Controller 2 can't be read | the screen kernel Lua runs on reports controller 1 only | a USB pad for player 2 (`pad(2)`), or turns on one controller, or the keypad as a second stick |
| Two colours in each 8-pixel run | the TMS9918A | design for it (`platform.md`), sprites for colour, `--clash-ok` for crossing lines |
| 4 sprites on a row | the TMS9918A | rotate sprite numbers so they flicker, or draw some things instead |
| The picture rate drops when much of the screen changes | the Z80 copies every change | sprites, small changes, `fps()` on a console (`budgets.md`) |
| The simulator and the emulated chip say `fps()` is 60 | neither models the Z80's time for a list | a console, or estimate from the bytes that change (`budgets.md`) |
| No `io`, `os`, `debug`, `utf8` or `package` | not on the cart | `file.*` for the card, `time()` and `frame()` for time, `require` from the script's folder |
| No clock or date | the cart has none | count plays or levels, not days |
| 32-bit numbers | the cart's Lua | integers wrap past 2,147,483,647, floats keep 7 digits: keep scores in integers, and long times in frames |
| 200 locals in a function or file | Lua | tables of related values |
| 5 seconds a call | the runtime stops a script that hangs | work in pieces across updates |
| 30 nested C calls | the chip's stack | fewer nested `pcall`s and metamethods |
| A file can't grow, files up to 1 MB, reads up to 4 MB | the card code | make saves with room (`saves.md`), split big data |
| The released LUA.CVP 0.1.10 has no `file.mkdir` or `file.delete` | added later | `if rawget(file, "mkdir") then pcall(file.mkdir) end`, and the same check before `file.delete` |
| LUA.CVP 0.1.10 seeds `math.random` with 31 bits | fixed later: 64 bits from the chip's random number generator | needn't matter. A card game that wants every shuffle possible on 0.1.10 can add bits: `local a = math.random(0); math.randomseed(); math.randomseed(a, math.random(0))` |
| A save over 504 bytes can be left half written if the power goes off | `file.save` writes over the old save in place, and only a save that fits in one sector is written in one go | two copies with a check (`saves.md`) when a lost save would hurt |
| An app's HOME isn't there on a new card | nothing makes it but the app | `file.mkdir()` in `init()` |
| Esc and a held `*` stop a script run from the Lua plugin's editor | that's how people get back to the editor | taps on `*`, never holds. An app has no editor, so neither stops it |
| Both fire buttons and `*` for 2 s, and RESET, go back to the menu | the cart's rule for every plugin | never ask for that combination |
| A USB pad counts as the controller too | the cart takes a pad's buttons as the fire buttons, `*` and `#` | read `pad(1)` or `btn()` for an action, not both |
| `pset` and `line` cost per pixel | drawing is on the cart's CPU | fills and `lines()`, and draw static parts only when `cleared` |
| Garbage collection pauses | Lua's collector runs as the script allocates | reuse tables and strings (`budgets.md`) |
| A clash fails the models' run | three colours in a run is a fault on the console (the log names the first 5 pictures with one, then counts the rest) | `PC_CLASH_OK=1` for `test/run.sh` and `CLASH_OK=1` for `sim/test.sh`, or `--clash-ok` when making the app |
| `lua/test/onarm.py --cache` stops some scripts early | an emulator bug with memory hooks on the PSRAM | run without `--cache` |
| `sim/lua.sh` builds every `lua/*.c` | the runtime is one folder | keep copies and experiments out of `lua/` |
| Lua is too slow for an emulator or a big physics loop | about 50,000 steps a frame | a C plugin (`parrot-cart-plugin`) |
