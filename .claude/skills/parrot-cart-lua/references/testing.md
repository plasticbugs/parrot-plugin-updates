# Testing a Lua script or app

Each tool proves some things and misses others. Use them from the top
down: the quick ones on every change, the slow ones before a hand-over.

| Tool | Proves | Misses |
|---|---|---|
| `tools/lua32.sh` with `lua/test/cartstub.lua` | the game's logic and rules, saves with and without a card, 32-bit number behaviour, clash and sprites per row (roughly) | the real drawing, speed, the console |
| `sim/lua.sh` | the picture exactly as the console shows it, clash with its place and colours, sound, the card as a folder, playing it by hand | speed (the computer is far faster), the Z80's time |
| the app's tests in `test/run.sh` | the app as the cart builds it, against models of the console, the card (FAT32 image) and USB, its save, and (with MAME) the real Z80 kernel's picture | speed, the Z80's time |
| the app's tests in `sim/test.sh` | the same runs in the simulator, on Linux, macOS and Windows | as above |
| `lua/test/onarm.py` | speed on the cart's real ARM code, heap use, stack depth | the Z80, the card, USB |
| a console | everything, and `fps()` | nothing, but it's the user's time: ask once it all passes |

## 1. Logic on the computer: lua32 and the cart stub

`tools/lua32.sh` builds Lua the way the cart does (5.4.8, 32-bit numbers,
the same libraries, the same limits) for the computer, and runs a script
in it. `lua/test/cartstub.lua` stands in for the cart: a model of the
screen, the sound, the controls and a card in a table. A few hundred
updates run in a fraction of a second, so a test can play a whole game.

```lua
-- test/game_test.lua: tools/lua32.sh test/game_test.lua
local cart = require("cartstub")       -- found in the kit's lua/test
cart.start{home = "/My Game"}           -- a card with /My Game on it
cart.load("src/main.lua")               -- runs the file, then init()
cart.run(600, function(f)               -- 600 updates and pictures
  return {right = f < 300, fire = f % 30 == 0}
end)
assert(cart.clash.runs == 0, cart.clash.first)
assert(cart.save_text("GAME.SAV") == "1")
cart.say("ok", cart.note)               -- print() is the cart's now
```

- Pull the rules out of `update()` into plain functions, and a test can
  call them directly too: `assert(score_for(3) == 300)`. End `main.lua`
  with `return {state = state, rules = rules}`: the cart ignores it, and
  `cart.game` hands it to the test.
- `cart.start{card = false}`, `{home_made = false}` and `{features =
  {"PADS"}}` test a missing card, a missing folder and a plugin built
  without a feature.
- `LUA_SEED=1 tools/lua32.sh ...` seeds `math.random` as the models do
  with `LUA_SEED=1`, so the stub and `test/run.sh` see the same game.
  `lua/test/run.sh host` checks that they agree.
- The stub draws as `lua/api.c` does, with the cart's font, and
  `lua/test/scripts/api.lua` (the runtime's check of every function)
  passes on it. `cart.start{text = "blocks"}` counts each letter as a
  solid block instead, which is stricter: it finds clash that text could
  make once it changes, such as a score with more digits.
- `lua/test/cartstub_test.lua` is a worked example: it plays
  `lua/examples/snake.lua` to its first apple and checks the save.

### What a good game test does

The tests behind a video poker game written in Lua are a good model:

- **Exact checks of the rules.** Every pay table against the published
  one, every kind of hand against its exact count, and a slow, obvious
  version of a function against the fast one the game uses.
- **Checks with a margin for chance.** A shuffle's first card over many
  deals, with a chi-square bound, and a bot's return over many hands
  within four standard errors of the exact figure.
- **Bots that play through `update()` and `draw()`** with each kind of
  input the game takes (the controller, a USB pad, a keyboard), many
  games long, with a check that they never get stuck in one phase and a
  clash check on every picture.
- **A second program for the big sums.** When a loop over every case is
  too slow in Lua, write it in C, load the game into the same Lua as the
  cart (the files in `lua/vendor/lua-5.4.8`, with the cart's 32-bit
  settings, as `tools/lua32.sh` builds them) and compare the two.

## 2. The simulator

```sh
sim/lua.sh game.lua --run --headless --ms 3000 --shot /tmp/shot.png
sim/lua.sh game.lua --run --headless --ms 5000 --strict \
    --script "500:joy=right 900:joy= 1200:key=5 1300:key= 2000:snap=play"
sim/lua.sh .                       # an app: built as the cart builds it, started as from Apps
sim/lua.sh . --no-home             # an app on a card without its HOME yet
```

Read the PNG after every change to the picture. The terminal names each
clash. `--strict` stops at the first. The script's words are in
`docs/testing.md`, and the simulator's options in `docs/simulator.md`. A
script's folder is the card, so saves land beside it. An app gets a card
folder, `build-sim/NAME-card`, with its HOME in it.

`fps()` reads 60 in the simulator whatever the picture costs, and the
computer runs Lua far faster than the cart. Neither says anything about
speed.

## 3. The app's tests

`tools/new-plugin.py --lua` writes an app's tests into `test/run.sh` and
`sim/test.sh`, named after its `.CVP`: for `GAME.CVP`, `game` (no card),
`game-card` (two runs on a card with HOME, then the save is checked),
`game-nohome` (a card without HOME), and `game-usb` if it uses USB
devices. Each run plays `--play`'s input for `--ms` milliseconds with
`LUA_SEED=1`, and fails on a Lua error, on "not enough memory", and on
any rule the models see.

```sh
NO_MAME=1 test/run.sh game game-card game-nohome     # the models
test/run.sh game                                     # and the MAME step (below)
sim/test.sh game game-card game-nohome               # the simulator
```

Edit the block between `# ---- the plugin in src/` and `# ---- the
examples` to check more: a note the app leaves (`'note "Score 120"'`), a
PSG byte (`'psg 9F'`), or a pattern that must not show (`'!...'`).

**Colour clash in the tests.** The models fail a run with three colours
in an 8-pixel run. A game of crossing lines can't pass that, so
`--clash-ok` (or `PC_CLASH_OK=1` for `test/run.sh` and `CLASH_OK=1` for
`sim/test.sh`) lets a run pass when clash is its only failure. Any other
failure still fails it, and so does a crash or a sanitizer report
(`test/clash-only.sh` decides).

**The MAME step** plays what the app sent through the console's real
kernel in MAME and compares the pictures. It needs the ColecoVision BIOS
(`coleco.zip`), which the kit can't include: ask the user which folder
holds theirs and pass it as `MAME_ROMPATH`. Never copy it into the
repository. MAME runs headless only (`tools/mame-replay.sh`).

## 4. Speed: the emulated chip

`lua/test/onarm.py` runs the app's real ARM build with the cart's timing.
`budgets.md`, "Measuring on the emulated chip", has the steps. Use it
when the game has many objects, long loops, or big drawing, and before
promising that something runs at full speed.

## 5. A console

Before a release, ask the user to try it on a ColecoVision and look for:

- `fps()` on a debug line in the busiest moment
- colours and smears on the TV, and text that's easy to read
- the sound's level next to a cartridge
- the controls' feel, RESET, the menu combo, and switching off and on
- the save after a restart, and a card without the app's folder

## When changing the runtime

Work on `lua/*.c` runs the runtime's tests too: `lua/test/run.sh` (the
models, and the card tests on macOS), `lua/test/onarm.sh` (the ARM build:
the timer, the benches, the stack) and `sim/test.sh lua`. See
`docs/lua.md`, "For people working on the runtime".
