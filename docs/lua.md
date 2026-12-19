# Lua

You can write programs for the cart in [Lua](https://www.lua.org), a small
language that's easy to learn. There are two ways to use it.

- **On the console.** The Lua plugin (`LUA.CVP`) has a text editor. Plug in
  a USB keyboard, type a script, and press Ctrl+R to run it.
- **With this kit.** Write a script on your computer, try it in the
  simulator, and build it into a plugin with a name and icon in the
  cart's menu.

Both run the same code, and a script written one way works the other way.

## A first script

```lua
local x = 0

function update()
  x = (x + 1) % 256
end

function draw()
  cls()
  print("Hello", 100, 80, YELLOW)
  circfill(x, 120, 6, LIGHT_GREEN)
end
```

On the console, start Lua from Apps on Home (on an older menu, the
Plugins page). It lists the scripts on
the card. Press Esc to leave the list and Ctrl+N for a new script, type
this in, and press Ctrl+R (or 4 on the keypad). Lua asks for a name the
first time and saves the script in the card's `/Lua` folder.

On your computer, save it as `first.lua` and run:

```sh
sim/lua.sh first.lua
```

That opens the script in the same editor, in a window. Press 4 to run it.
Add `--run` to skip the editor and start the script at once. The simulator
needs SDL3 and a C compiler (`docs/simulator.md`).

To put a script on the card yourself, copy it into `/Lua`. Then open it
from the cart's menu like any other file.

## The keys

In the editor:

| Key | What it does |
|---|---|
| Ctrl+R, or keypad 4 | saves the script and runs it |
| Ctrl+S, or keypad 1 | saves |
| Ctrl+O, or keypad 2 | lists the scripts in `/Lua` to open one |
| Ctrl+N, or keypad 3 | starts a new script |

While a script runs:

| Key | What it does |
|---|---|
| Esc | stops the script and goes back to the editor |
| keypad `*`, held for two seconds | the same, without a keyboard |
| RESET | goes back to the cart's menu |
| both fire buttons and `*`, held for two seconds | the same, and so do Select and Start on a USB pad |

When a script has a mistake, Lua stops it and goes back to the editor. The
cursor is on the line, and the message is at the top and bottom of the
screen until you press a key.

## How a script runs

Lua runs your file once from top to bottom. Then it calls three functions,
if you wrote them:

| Function | When Lua calls it |
|---|---|
| `init()` | once, after the file has run |
| `update()` | 60 times a second. Move things and read the controls here |
| `draw(cleared)` | each time the console is ready for a new picture. Draw here |

A script needs `update()` or `draw()`, or both.

Draw the whole picture in `draw()` every time. The cart compares it with
what the TV already shows and sends the console only the difference, so
redrawing costs little. `cleared` is true when the screen was wiped and
nothing of your last picture is left. A script that builds its picture up
bit by bit uses it to know when to start over (`lua/examples/colours.lua`).

## The screen

The screen is 256 pixels wide and 192 high. `x` runs from 0 at the left to
255, and `y` from 0 at the top to 191. Drawing off the edge is fine.

There are 15 colours. Each has a number and a name:

| | | | |
|---|---|---|---|
| 1 `BLACK` | 2 `GREEN` | 3 `LIGHT_GREEN` | 4 `DARK_BLUE` |
| 5 `BLUE` | 6 `DARK_RED` | 7 `CYAN` | 8 `RED` |
| 9 `LIGHT_RED` | 10 `DARK_YELLOW` | 11 `YELLOW` | 12 `DARK_GREEN` |
| 13 `MAGENTA` | 14 `GRAY` | 15 `WHITE` | |

Colour 0 is the video chip's "see-through", which shows as black here.

The console can show two colours in each group of 8 pixels along a row
(pixels 0 to 7, 8 to 15, and so on), so a third colour in a group turns
into one of the other two. Drawing on a grid of 8 pixels keeps colours
apart, and sprites have no such limit.

Text follows the same rule. Each letter sits in a box 6 pixels wide and 8
high, and `print` draws only the letter's pixels, so whatever was there
before shows around them. Capitals and most small letters use the top 7
rows. The tails of g, j, p, q and y, and the comma, reach into the 8th
row. A panel behind a line of text needs to be 8 rows high (16 at scale 2).
If it's shorter, those tails land on whatever is below the panel and can
make a third colour there. Letters are 6 pixels wide, so they don't line
up with the groups of 8. Keep a line of text on one background colour, and
start and end a panel on the 8-pixel grid, so each group the text touches
holds just the panel's colour and the text's.

The simulator finds clashes for you. When a picture has a third colour in
a group, it says so in the terminal, with where the first one is and which
colours they are. Add `--strict` (`sim/lua.sh game.lua --run --strict`) to
stop the script there. The cart doesn't check this.

When you leave a colour out, the function uses the last colour you gave.

### Drawing

| Function | What it does |
|---|---|
| `cls(colour)` | fills the screen. Without a colour, black |
| `pset(x, y, colour)` | sets one pixel |
| `pget(x, y)` | gives the colour of a pixel, or 0 off the screen |
| `line(x1, y1, x2, y2, colour)` | draws a line |
| `lines(points, x, y, colour, angle, scale)` | joins a list of points `{x1, y1, x2, y2, ...}` with lines, drawn around `x, y`. `angle` turns them (in radians, clockwise) and `scale` sizes them. A `false` in the list starts a new line, and a lone point is one pixel |
| `rect(x, y, w, h, colour)` | draws the outline of a box `w` wide and `h` high |
| `rectfill(x, y, w, h, colour)` | draws a filled box |
| `circ(x, y, r, colour)` | draws a circle around `x, y` |
| `circfill(x, y, r, colour)` | draws a filled circle |
| `print(text, x, y, colour, scale)` | writes text. A letter is 6 pixels wide and 8 high, and `scale` 2 doubles that. It gives back the `x` after the last letter |
| `print(text)` | writes on the next line down, starting at the top after `cls()`. In the simulator it also goes to the terminal, which is handy for finding mistakes |
| `image(rows)` | makes a small picture from a list of strings. Each character is a pixel: `0` to `9` and `a` to `f` are colours 0 to 15, and `.` is see-through |
| `blit(img, x, y, flip_x, flip_y, colour)` | draws a picture made by `image`. `flip_x` and `flip_y` mirror it. With a colour, every pixel is drawn in that colour |

A picture from `image` has `img.w` and `img.h`, its width and height.

`lines` draws a whole shape in one call, which is much quicker than a
`line` for each side, and turning it costs nothing. A shape drawn
pointing right, turned by `math.atan(dy, dx)`, points along `dx, dy`:

```lua
local ARROW = {8, 0, -6, -5, -3, 0, -6, 5, 8, 0}
lines(ARROW, x, y, YELLOW, math.atan(dy, dx))
```

### Sprites

A sprite is a small shape in one colour that the console draws on top of
the picture. Moving a sprite is quick, and it never rubs out what's under
it, so sprites are the way to make things move smoothly.

| Function | What it does |
|---|---|
| `shape(n, rows)` | defines shape `n` from 8 strings of 8 characters, or 16 of 16. A `.` is see-through and anything else is a pixel |
| `sprite(n, x, y, shape, colour)` | shows sprite `n` (1 to 32) at `x, y` with that shape |
| `sprite(n)` | hides sprite `n` |
| `zoom(true)` | shows every sprite at twice its size. `zoom(false)` goes back |

There are 32 sprites, and sprite 1 is in front. Shapes are all 8x8 (up to
256 of them) or all 16x16 (up to 64). The console shows 4 sprites on any
one row of the TV picture. A fifth on the same row doesn't show there.

Every row a sprite covers counts toward those 4. With `zoom(true)`, an 8x8
shape covers 16 rows and a 16x16 shape covers 32, so zoomed sprites share
rows much more often. Four zoomed 16x16 sprites side by side fill a
32-row band, and a fifth that reaches into that band doesn't show on
those rows.

```lua
shape(1, {
  "..####..",
  ".######.",
  "########",
  "########",
  "########",
  "########",
  ".######.",
  "..####..",
})
sprite(1, 120, 90, 1, RED)
```

## Sound

The console's sound chip has three voices that play tones and one that
plays noise. Volume goes from 0 (silent) to 15, and 15 is what you get if
you leave it out. `time` is how long the sound lasts, counted in updates,
so 60 is one second. Without it the sound plays until you change it.

| Function | What it does |
|---|---|
| `tone(voice, hz, volume, time)` | plays a tone on voice 1, 2 or 3. The lowest the chip can play is 110 Hz |
| `note(voice, name, volume, time)` | plays a note by name, like `"C4"`, `"F#3"` or `"Bb5"`. `"C4"` is middle C. A number is a MIDI note number |
| `noise(kind, volume, time)` | plays noise. Kinds 1 to 3 are a hiss from high to low, and 4 is a hiss at the pitch of voice 3. Kinds 5 to 8 are the same as a buzz |
| `volume(voice, level)` | turns a sound that's playing up or down without starting it again, so it can fade out. Voice 4 is the noise |
| `mute()` | stops all four |

## The controller

`btn` and `btnp` read the console's controller. If a USB game pad is
plugged in, it counts too. Its d-pad or left stick is the stick, B is
`fire`, A is `fire2`, and X and Y are the keypad's `*` and `#`.

| Function | What it does |
|---|---|
| `btn(name)` | true while that button is held. The names are `"up"`, `"down"`, `"left"`, `"right"`, `"fire"` (the left button) and `"fire2"` (the right one) |
| `btnp(name)` | true only on the update when it was pressed |
| `keypad()` | the keypad key that's held, as `"0"` to `"9"`, `"*"` or `"#"`, or `nil` |
| `keypadp()` | the keypad key that was just pressed, or `nil` |

A script started from the editor stops when `*` is held for two seconds.

Only controller 1 can be read. The screen kernel, which Lua runs on,
doesn't report controller 2, so a game for two controllers uses a USB
pad for the second player (`pad(2)`).

## USB

USB devices plug into a powered hub, and the hub into the cart.

| Function | What it does |
|---|---|
| `key(name)` | true while that key of a USB keyboard is held. A key's name is its character (`"a"`, `"1"`, `"/"`) or a word: `"space"`, `"return"`, `"backspace"`, `"tab"`, `"up"`, `"down"`, `"left"`, `"right"`, `"lshift"`, `"lctrl"`, `"f1"` and so on |
| `pad(n)` | USB game pad 1 or 2 as a table, or `nil` if it isn't plugged in. The buttons are true or false: `up`, `down`, `left`, `right`, `south`, `east`, `west`, `north`, `l`, `r`, `zl`, `zr`, `minus`, `plus`, `home`, `capture`, `lstick`, `rstick`. The sticks are `lx`, `ly`, `rx`, `ry`, from -2048 to 2047 with up as positive. `kind` is the pad's type |
| `mouse()` | a USB mouse as a table, or `nil`. `x` and `y` are a pointer that stays on the screen, `dx` and `dy` are how far it moved since the last update, `left`, `right` and `middle` are its buttons, and `wheel` is the wheel |
| `midi.send(byte, ...)` | sends a MIDI message to a MIDI device on the hub. It gives back true if it went. A string is sent as it is |
| `usb.status()` | a table that counts what's plugged in: `pads`, `keyboards`, `mice`, and `midi` (true or false) |
| `usb.mode()` | `"host"` when the port is ready for devices |

Buttons on a pad are named by where they are. `south` is the bottom one,
which is B on a Nintendo pad and A on an Xbox pad.

Lua also calls these functions, if you wrote them:

| Function | When Lua calls it |
|---|---|
| `keypressed(key, char)` | a key went down. `char` is the character it types, or `nil` for a key like an arrow |
| `keyreleased(key)` | a key came up |
| `midimessage(status, a, b)` | a MIDI message came in from a MIDI keyboard |

Esc stops a script that was started from the editor, so a script doesn't
see that key.

## Time and memory

| Function | What it does |
|---|---|
| `time()` | seconds since the script started |
| `frame()` | how many times `update()` has run |
| `fps()` | pictures sent to the console in the last second |
| `mem()` | two numbers: bytes of memory in use, and bytes free |
| `menu_note(text)` | leaves a line for the cart's menu to show when you go back to it. Up to 32 characters |

`WIDTH` is 256 and `HEIGHT` is 192.

## Files on the card

A name without a folder means a file next to your script. A name that
starts with `/` is a path from the top of the card.

| Function | What it does |
|---|---|
| `file.save(name, text)` | keeps a string in a file, for a high score or a saved game. The file is made the first time, with room for 4000 bytes. `file.save(name, text, room)` makes it with a different amount of room |
| `file.load(name)` | gives the string back, or `nil` if there's no save yet |
| `file.read(name, offset, count)` | reads a file as a string. Without `offset` and `count`, all of it |
| `file.size(name)` | its size in bytes, or `nil` if there's no such file |
| `file.list(folder)` | the folder's entries. Each is a table with `name`, `size` and `folder` (true for a folder) |
| `file.create(name, size)` | makes a file of that size, full of zeros, if it isn't there yet. It gives back true if it made it |
| `file.write(name, offset, text)` | writes over part of a file |
| `file.delete(name)` | deletes a file. It gives back true if it deleted it, and false if there was no such file. It won't delete a folder |
| `file.mkdir(name)` | makes a folder, and the folders above it that aren't there yet. It gives back true if it made it, and false if it was there. `file.mkdir()` makes the script's folder |

A file on the card can't grow after it's made. That's why `file.save`
makes the file with room to spare, and why `file.write` only writes over
what's there. To make a save bigger, delete it and save it again with more
room. A script reads up to 4 MB at a time and makes files up to 1 MB.

A save of up to 504 bytes is written to the card in one go, so switching
off at the wrong moment leaves the old save or the new one. A longer save
can be left half written. For a game where that would hurt, the
`parrot-cart-lua` skill (`.claude/skills/parrot-cart-lua/references/saves.md`)
has a save in two copies that survives it.

Only delete files your script made, such as its saves. The rest of the
card belongs to the person using the cart.

The card may be missing, so a save can fail. A game that should keep going
wraps it:

```lua
pcall(file.save, "SCORE.SAV", tostring(best))
```

`file.mkdir` and `file.delete` are new, and the Lua plugin up to 0.1.10
doesn't have them. A script that may run on an older one checks first:

```lua
if rawget(file, "mkdir") then pcall(file.mkdir) end
```

## More than one file

| Function | What it does |
|---|---|
| `require("name")` | runs `name.lua` from the script's folder, once, and gives back what it returned |
| `dofile(name)` | runs a file every time it's called |
| `loadfile(name)` | reads a file and gives it back as a function |

## Lua on the cart

This is Lua 5.4 with these libraries: the basic functions, `string`,
`table`, `math` and `coroutine`. There is no `io`, `os`, `debug`, `utf8` or
`package`. The Lua manual is at <https://www.lua.org/manual/5.4/>.

`math.random` starts from a new seed each time a script starts, 64 bits
from the chip's random number generator, so a script doesn't need
`math.randomseed`. `math.randomseed(n)` gives the same numbers every
time, for a puzzle of the day or a replay. (The Lua plugin up to 0.1.10
seeds with 31 bits.)

Numbers are 32 bits. Whole numbers go up to 2,147,483,647, and other
numbers keep about 7 digits. The cart's chip does 32-bit arithmetic in one
step, and each value takes half the memory that 64-bit numbers would.

Brackets, function calls from C and `pcall` can nest 30 deep. A function
that calls itself can go much deeper than that, because Lua keeps those
calls on the heap, not on the chip's stack.

A function can have up to 200 local variables, and the top level of a file
counts as a function too. A long script that declares a `local` for every
setting and picture at the top can reach that, and Lua then stops with
"too many local variables". Put related values in a table instead, such as
`local ship = {x = 120, y = 90, speed = 2}`.

## When something goes wrong

- A mistake in the script stops it. From the editor you go back to the
  line. A script built into a plugin shows the message and the line on
  the screen, and the fire button runs it again.
- A function that runs for 5 seconds without finishing is stopped the same
  way. The message has the line it was on. Each call of `update()`,
  `draw()` and the other functions Lua calls gets 5 seconds. The first run
  of your file from top to bottom gets 5 seconds too, and so does
  `init()`. A script that builds a lot when it starts, such as big tables
  or a level, can do that work in `init()`, or a piece at a time in
  `update()`. Time spent reading files from the card doesn't count.
- RESET works at any time, even in a loop that never ends.

## Speed

On the cart, Lua runs about 3 million simple steps a second, which is
about 50,000 in each TV frame. Some figures from `lua/test/onarm.sh`:

| | Time on the cart |
|---|---|
| 200,000 turns of a loop that adds numbers | 0.20 s |
| moving 100 things with `x`, `y`, `dx`, `dy` fields | 0.7 ms |
| `update()` for a game with 20 things, each checked against the others | 1.0 ms |
| `fib(22)`, 57,000 function calls | 0.11 s |
| filling, adding up and sorting a list of 5,000 numbers | 0.15 s |
| `cls()`, on a screen with a little drawn on it | 0.6 ms |
| a `pset()`, or a short `line()` | 0.006 to 0.011 ms |
| a 4-sided shape with `lines()`, turned | 0.03 ms |

A TV frame is 16.7 ms, so there's room for a game with a few dozen things
on the screen. Lua is too slow to write an emulator in.

If `update()` takes longer than a frame, Lua calls it less often and
catches up by up to 4 calls when it can.

The picture is a separate limit. The console can take about 1,900 bytes
of changes in a frame.

| What changes | Pictures a second |
|---|---|
| sprites only, or a few small things | 60 |
| a full line of text | 30 to 60 |
| the whole screen | 4 to 8 |

So move things with sprites, and change the background a little at a time.
`fps()` tells you what a script is getting on the cart. The simulator
sends a list every frame however much it holds, so there `fps()` can
read 60 where the console would show fewer. Try a busy script on a
console.

## Memory

A script has two kinds of memory, and Lua uses both without your help.

- About 75 KB of the chip's memory in the Lua plugin, which is fast.
  Small things go here: numbers, short strings, small tables. An app
  built without some of the USB devices has more (below). An app's
  scripts are kept in this memory too, packed to about a third of their
  size, so a big script leaves less.
- 8 MB of slower memory. Anything of 4 KB or more goes here, and so does
  everything else once the fast memory is full.

`mem()` gives the totals.

## Your script as an app

A script can be an app: a `.CVP` with a name and icon in the cart's menu,
under Apps. The script is built into the plugin, so there's nothing else
to copy to the card, and it starts at once, with no editor.

`tools/new-plugin.py` makes one from your script, in a copy of this kit:

```sh
tools/new-plugin.py --lua game.lua --name "My Game" --by "Your Name" \
    --home "/My Game" --files enemy.lua level1.txt
tools/new-plugin.py --lua --name "My Game" --by "Your Name"     # from a starter script
```

It copies the script as `src/main.lua`, turns on the USB devices it
calls (`pad`, `key`, `mouse`, `midi`), and writes the build, the icon,
READMEs to fill in, and tests that play the app with and without a card
(`--play`, `--ms` and `--save` set them up, and `tools/new-plugin.py
--help` lists the rest). The build lines it writes look like this:

```cmake
add_executable(mygame)
cvcart_features(mygame PSRAM CARD PADS)
parrotcart_lua(mygame MAIN src/main.lua FILES src/enemy.lua src/level1.txt HOME "/My Game")
cvcart_plugin(mygame ID yourname.mygame NAME "My Game" VERSION 0.1.0 BY "Your Name"
              HOME "/My Game" ICON src/icon.txt README CART-README.md)
```

- `MAIN` is the script the plugin starts.
- `FILES` are the rest. `require` and `file.read` find them by their path
  from `MAIN`'s folder, so `src/enemy.lua` is `require("enemy")`.
- `HOME` is the app's folder on the card, for its saves. Give
  `cvcart_plugin` the same one. Nothing makes it for you, so call
  `file.mkdir()` before the first save (the starter script does).
- `cvcart_features` always needs `PSRAM` and `CARD`. Each USB device you
  leave out gives Lua more fast memory: an app with none has about
  130 KB. A function whose device is off stops the script with a message
  that says so.
- The scripts are stored packed when that saves room, and unpacked when
  they're loaded, which takes a few hundredths of a second.

Try it on your computer with `sim/lua.sh .` in the app's folder (`--no-home`
starts it on a card without its folder), and run its tests with
`test/run.sh` and `sim/test.sh` (`docs/testing.md`). Then build it the
usual way (`docs/getting-started.md`) and copy the `.CVP` into
`/PLUGINS`. Say in your README's credits that the plugin contains Lua
(MIT, <https://www.lua.org>).

## Testing a game

`tools/lua32.sh` runs a script on your computer in the same Lua as the
cart: 32-bit numbers, the same libraries and the same limits. With
`lua/test/cartstub.lua` in place of the screen, the sound, the controls
and the card, a test can play a whole game in a moment and check its
rules, its saves and its colours:

```lua
-- test/game_test.lua, run with tools/lua32.sh test/game_test.lua
local cart = require("cartstub")
cart.start{home = "/My Game"}                 -- {card = false}: no card
cart.load("src/main.lua")
cart.run(600, function(f) return {fire = f % 60 == 0, right = true} end)
assert(cart.clash.runs == 0, cart.clash.first)
assert(cart.save_text("GAME.SAV") ~= nil)
```

The top of `cartstub.lua` lists what it can do, and
`lua/test/cartstub_test.lua` is a worked example. It doesn't measure
speed: the simulator doesn't either, so try a busy game on a console.

## Examples

These are in `lua/examples`. Copy them into `/Lua` on the card to try them
on the console.

| Script | What it shows |
|---|---|
| `hello.lua` | text, a shape that moves, the stick, a sound |
| `sprites.lua` | twelve sprites bouncing around |
| `colours.lua` | a pattern in all 15 colours, drawn a little at a time |
| `snake.lua` | a small game with a score that's saved on the card |

## For people working on the runtime

The Lua plugin is in `lua/`. `lua/main.c` starts with a description of how
it works.

```sh
cmake -S lua -B build-lua -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk
ninja -C build-lua                  # build-lua/LUA.CVP
lua/test/run.sh                     # the runtime on the console's model, and tools/lua32.sh
lua/test/onarm.sh                   # the cart's build on an emulated chip
sim/test.sh lua                     # the editor and scripts in the simulator
```

`lua/test/onarm.sh` needs Python with `unicorn` and `pyelftools`. It runs
the speed test above, checks that the deepest nesting fits the stack, and
runs the API test on the cart's code.
