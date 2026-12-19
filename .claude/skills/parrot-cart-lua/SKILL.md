---
name: parrot-cart-lua
description: Write, port, debug, speed up and package Lua scripts, games and apps for Parrot Cart, the ColecoVision SD cartridge, and its Lua plugin (LUA.CVP). Use this whenever someone wants a Lua game, toy, tool or demo for the cart or the ColecoVision, wants to bring a Lua (or PICO-8 or LÖVE style) game over, asks why a script is slow, runs out of memory, shows the wrong colours or loses its save, or wants to turn a script into an app plugin with a name and icon in the cart's menu (tools/new-plugin.py --lua, parrotcart_lua()). Also use it for questions about docs/lua.md, lua/api.c, sim/lua.sh, tools/lua32.sh, file.save and file.mkdir on the cart, or a .lua file in a copy of the starter kit.
---

# Lua on Parrot Cart

Parrot Cart runs Lua 5.4 on its RP2350, and the ColecoVision shows the
picture and plays the sound. A script is either a `.lua` file people put
in `/Lua` on the card and open with the Lua plugin, or an **app**: the
script built into a separate `.CVP` with a name, an icon and a folder
for its saves. This skill covers both, from the first line to the
release.

**This skill or `parrot-cart-plugin`?** Use this one for anything written
in Lua. Use `parrot-cart-plugin` (beside this one in `.claude/skills/`)
for plugins in C, for the cart's general rules, and for the release steps
every plugin shares, which this skill points to. Work on the Lua runtime
itself (`lua/*.c`) uses both.

`docs/lua.md` is the API: every function, its arguments and what it gives
back. Read it before writing a script, and don't restate it to the user.
This skill is what the guide doesn't say: how to design for the machine,
what things cost, how to test, and how to ship.

## The machine, in five lines

- 256x192 pixels, 15 colours, and **two colours in each 8-pixel run of a
  row**. A third turns into one of the other two on a real TV.
- 32 sprites of one colour each, at most **4 on a row**. They move
  without touching the picture under them.
- Three square-wave voices and a noise voice (SN76489).
- One controller (stick, two fire buttons, a 12-key keypad), plus USB
  pads, a keyboard, a mouse and MIDI through a hub. Controller 2 can't be
  read from Lua.
- About 50,000 simple Lua steps in a 16.7 ms TV frame, and the console
  takes about 1,900 bytes of picture changes a frame.

`references/platform.md` turns these into design rules.

## Pick the shape first

| They want | Make | Start with |
|---|---|---|
| to try an idea, or share a script people open from `/Lua` | a script | `sim/lua.sh game.lua --run` |
| a game or tool in the menu with a name and an icon | an app | `tools/new-plugin.py --lua game.lua ...` |
| an app from nothing | an app | `tools/new-plugin.py --lua --name ...` (a starter script) |

The same file works both ways. A script grows into an app without
changes, and `references/shipping.md` has the steps.

## Work in this order

1. **Design for the screen.** Decide what's a sprite, what's drawn, and
   which colour each 8-pixel column gets before writing draw code
   (`references/platform.md`). Clash is the most common fault, and it's
   cheaper to design out than to fix.
2. **Write the logic so it can run without the cart.** Keep rules,
   scoring and state in plain functions that `update()` calls. Then
   `tools/lua32.sh` runs them on the computer in the same Lua as the cart, fast,
   with `lua/test/cartstub.lua` in place of the screen, sound and card
   (`references/testing.md`).
3. **Run it in the simulator after every change to the picture.**
   `sim/lua.sh game.lua --run --headless --ms 3000 --shot /tmp/shot.png`,
   then read the PNG. It prints each colour clash with its place and
   colours. `--strict` stops at the first one.
4. **Check the budgets** (`references/budgets.md`): time in `update()` and
   `draw()`, how much of the picture changes each frame, memory, the 200
   locals and the 5 second limits.
5. **Make saves survive anything** (`references/saves.md`): no card, no
   folder, an old save, a full save file.
6. **Test it the way the cart will run it**: the models
   (`test/run.sh`), the simulator's tests, and for speed the emulated chip
   (`references/testing.md`).
7. **Ship it** (`references/shipping.md`), with public text in the house
   style (`references/public-text.md`).
8. **Ask for a console run.** `fps()` on a real console is the only true
   picture rate, and the sound and colours need a TV.

## Rules that save a release

- Draw the whole picture in `draw()` each time. The cart sends only what
  changed. Keep what changes small: move things with sprites, and change
  the background a little at a time.
- Don't make a table, a closure or a string in `update()` or `draw()` when
  one made once would do. Garbage costs time later, at a moment you don't
  pick.
- Wrap every card call that can fail: `pcall(file.save, NAME, text)`.
  Before the first save, make the app's folder:
  `if rawget(file, "mkdir") then pcall(file.mkdir) end`. The released
  LUA.CVP 0.1.10 has no `file.mkdir` or `file.delete`, hence the check.
- An app's scripts are copied into the chip's RAM with the rest of the
  plugin, so a big script leaves less fast memory. Watch the build's
  "bytes free" line (`references/budgets.md`).
- Don't seed `math.random`. The cart seeds it from its random number
  generator at each start. `math.randomseed(n)` is for a sequence that
  repeats, like a puzzle of the day.
- Never ask the player to hold `*` for two seconds, or both fire buttons
  and `*`: those stop the script or go back to the menu.
- A script reads controller 1 only. A second player uses a USB pad
  (`pad(2)`).
- MAME, if you run it, is always headless (`tools/mame-replay.sh` shows
  how). The kit's test scripts already are.
- Never commit ROMs, BIOS files, saves, other people's art or built `.CVP`
  files. Don't push, tag or release for the user. Hand them the commands.

## Where to look

| For | Read |
|---|---|
| every Lua function, the keys, errors, speed and memory figures | `docs/lua.md` |
| colour clash, sprites, text, lines, sound, the controls | `references/platform.md` |
| frame time, picture rate, memory, limits, garbage | `references/budgets.md` |
| saves, the app's folder, a missing card | `references/saves.md` |
| lua32, the simulator, the models, MAME, the emulated chip | `references/testing.md` |
| scripts in `/Lua`, apps, `new-plugin.py --lua`, READMEs, releases | `references/shipping.md` |
| what the cart can't do, and what to do instead | `references/limits.md` |
| how READMEs and release notes are written | `references/public-text.md` |
| the simulator's options and keys | `docs/simulator.md` |
| the test runners, `PC_CLASH_OK` and `CLASH_OK` | `docs/testing.md` |
| releasing any plugin | `docs/release-checklist.md`, and the `parrot-cart-plugin` skill |
| example scripts | `lua/examples/` (`snake.lua` saves a score) |
