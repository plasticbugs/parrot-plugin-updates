# Budgets

What a script can spend each frame, and how to tell when it spends too
much. `docs/lua.md` ("Speed", "Memory", "When something goes wrong") has
the measured figures this page builds on.

## Time on the cart

A TV frame is 16.7 ms. The cart calls `update()` 60 times a second and
`draw()` whenever the console is ready for a picture. Lua runs about
3 million simple steps a second, 50,000 a frame, on the cart's 150 MHz
Cortex-M33.

- Aim for `update()` and `draw()` together **under about 10 ms** in the
  busiest moment. The rest of the frame goes to comparing the picture,
  building the console's list, the card, USB and the garbage collector.
- If `update()` falls behind, the cart calls it less often and catches up
  by up to 4 calls at once. The game slows down and then jumps. Keep
  game speed in updates, not in `time()`, so a slow moment is slow
  motion, not a skip.
- Things that cost more than they look:
  - a `pset` or `line` per pixel over a large area (`platform.md`)
  - `string.format` and `..` in `draw()` for text that didn't change
  - checking every object against every other: 20 is fine (1 ms), 100
    is 25 times that. Use a grid of cells for many objects
  - `table.insert` and `table.remove` from the front of a long list. Swap
    the last one into the hole instead
  - `ipairs` and `pairs` in the innermost loop are fine. Closures made
    per call aren't
- The computer is far faster than the cart, so a script that's smooth in
  the simulator can be slow on the cart. Measure on the emulated chip
  (below) or a console.

## The picture rate

The console has to copy every change into its video chip, and its Z80 is
slow. About 1,900 bytes of changes fit in a frame.

- A changed 8-pixel run costs its pattern byte and its colour byte, plus
  the list's overhead. Measured in MAME on the screen kernel: about 195
  Z80 cycles a command, 30 a copied byte and 33 a filled one, against
  59,700 in a frame.
- A list that takes two frames to copy gives 30 pictures a second, three
  frames 20. A game of lines that changes much of the screen can sit at
  30 to 40. Sprites cost a few bytes each whatever they cover.
- **`fps()` on a console is the only true figure.** The simulator and
  `lua/test/onarm.py` hand the console a list every frame however big,
  so there `fps()` says 60. Ask the user to show `fps()` on a debug line
  and read it on the TV.
- To change less: move things with sprites, redraw only what moved, keep
  big areas one colour, and draw the score only when it changes (or
  accept that its runs are compared and skipped).

## Memory

**The app's size is the first budget.** The whole plugin (the runtime's
code, its constants and the scripts built in) is copied into the chip's
RAM, and what's left is Lua's fast heap. So every byte of script an app
carries comes out of fast memory. Scripts are stored deflated (below),
about a third of their size: an 88 KB video poker script left 5,476
bytes free when it was stored as it is, and leaves 65,140 now. Keep the
build's "bytes free" line in view as the script grows.

Lua has two heaps and uses both without help (`docs/lua.md`, "Memory"):

- **Fast memory**: the chip's SRAM between the plugin's code and data
  and `0x2007EC00`. The build's last line gives it: `N bytes free below
  0x2007EC00`. It's about 76,800 for the Lua plugin itself (all USB
  devices and the editor), and an app gets more when it leaves out USB
  features: a snake app with no USB has about 132,400, and Vector Storm
  (pads and keyboard) about 76,000. Each USB feature costs RAM whether the script uses it or
  not.
- **PSRAM**: 8 MB, slower. Blocks of 4 KB or more go there, and
  everything else does once the fast heap is full. Big tables and long
  strings live there, and that's fine for data read now and then.
- An app's built-in `.lua` files are stored deflated in the plugin (when
  that saves more than the 3 KB the inflater costs) and inflated into
  PSRAM to be compiled, then the text is freed. Vector Storm's 44.6 KB
  script takes 14.4 KB of the plugin's RAM. Inflating it at start takes
  about 34 ms on the cart, and compiling it about 112 ms.
- Other built-in files (`--files levels.txt`) are stored as they are.
  Big data packs better as a `.lua` file that returns a string or a
  table, or it can live on the card in HOME and be read with
  `file.read` when it's needed.
- `mem()` gives the bytes in use and free, both heaps together. Show
  them on a debug line during a long run: a number that keeps climbing
  is a leak (a table that's added to and never cleared).

## Garbage

The collector is incremental and runs as the script allocates. It costs
time in proportion to what the script throws away.

- Make tables, strings and closures once (at the top of the file or in
  `init()`) and reuse them. Reset fields rather than making a new table
  for each shot or particle. A pool of objects with an `alive` flag is
  the usual shape.
- Don't build strings in `update()`. Build the score's text when the
  score changes.
- Avoid `collectgarbage("collect")` during play. It stops everything
  until it's done. Between levels or on a title screen it's fine.

## Hard limits

| Limit | What happens | Instead |
|---|---|---|
| 200 locals in a function, and the file's top level is one | "too many local variables" when the file loads | group settings and pictures in tables (`local ART = {ship = ..., rock = ...}`) |
| 5 seconds for the file's first run, for `init()`, and for each call of `update()`, `draw()` and the others | the script stops with the line it was on | build big things a piece at a time in `update()`, or in `init()` |
| 30 nested C calls (brackets, `pcall`, metamethods, `string.gsub` callbacks) | "C stack overflow" | flatten deep `pcall` chains. Lua calls that call themselves can go much deeper |
| `string.find` patterns | "pattern too complex" past 100 levels | simpler patterns, or a loop |
| 32-bit numbers | integers wrap past 2,147,483,647, floats keep about 7 digits | keep scores and counters in integers, and `time()` for short spans |
| files | a script reads up to 4 MB at a time and makes files up to 1 MB, and a file can't grow | `saves.md` |

## Measuring on the emulated chip

`lua/test/onarm.py` runs an app's real ARM build on an emulated
Cortex-M33 with the cart's timing (1.5 cycles an instruction at 150 MHz),
from start to a note that starts with `end`, and prints each note the
script leaves. `time()` there is the cart's time, so a script can time
itself.

1. Make a bench copy of the app (a folder with a `CMakeLists.txt` like
   the app's, and `main.lua` with these lines at the end). It plays
   itself, and every 300 updates leaves a note with what `update()` and
   `draw()` cost:

   ```lua
   local PLAY = {[30] = "fire", [40] = "up", [80] = "right"}   -- by frame()
   function btnp(name) return PLAY[frame()] == name end
   function btn(name) return PLAY[frame()] == name end
   local game_update, game_draw = update, draw
   local busy, worst, calls = 0, 0, 0
   local function timed(f, ...)
     local t = time()
     f(...)
     t = time() - t
     busy, calls = busy + t, calls + 1
     if t > worst then worst = t end
   end
   function update()
     timed(game_update)
     local f = frame()
     if f % 300 == 0 then
       menu_note(string.format("%d: %.2f ms a call, %.2f at most", f, busy * 1000 / calls, worst * 1000))
       busy, worst, calls = 0, 0, 0
     end
     if f == 900 then menu_note("end") end
   end
   function draw(cleared) timed(game_draw, cleared) end
   ```

   A game that keeps `local btn = btn` at its top needs those lines
   before that one instead.
2. Build it (`ninja -C build`, which writes `build/TARGET.elf`).
3. Run it with Python that has unicorn and pyelftools:
   `python lua/test/onarm.py build/TARGET.elf --seconds 60`. Each note is
   printed as it's left. At the end it prints how deep the C stack went
   and how much of each heap was used.

For `lua/examples/snake.lua` this gives about 1 ms a call, 1.5 at most.
If `frame()` falls behind `time() * 60`, the cart couldn't keep up.
`lua/test/onarm.sh` runs the runtime's benches the same way. The
emulator doesn't model the Z80's time for a list (above), the card or
USB.
