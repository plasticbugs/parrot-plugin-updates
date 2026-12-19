# Saves

`docs/lua.md`, "Files on the card", lists the file functions. This page
is how to use them so a save never stops a game.

## Where a file goes

A name without a folder is relative to the script's folder:

- a script opened from the card: the folder it's in, usually `/Lua`
- an app: its `HOME`, the folder given to `parrotcart_lua(... HOME ...)`
  and `cvcart_plugin(... HOME ...)` (they must be the same)

A name starting with `/` is from the top of the card. Use plain names for
saves, so the same script works from `/Lua` and as an app.

## The app's folder may not be there

The cart doesn't make an app's `HOME`. A new card, or one the player
tidied, won't have it, and `file.save` into a missing folder fails with
"no such folder". Make it first:

```lua
function init()
  if rawget(file, "mkdir") then pcall(file.mkdir) end
  local ok, text = pcall(file.load, "GAME.SAV")
  best = ok and tonumber(text) or 0
end
```

- `file.mkdir()` with no name makes the script's folder (and any folder
  above it), and gives back true if it made it, false if it was there.
  `file.mkdir("levels")` makes a folder in it.
- `rawget(file, "mkdir")` is there because the released Lua plugin,
  LUA.CVP 0.1.10, has no `file.mkdir`, and no `file.delete` either. An
  app built with this kit has both, but a script shared for `/Lua` may
  meet the older plugin. `rawget` reads the table without stopping the
  script, and a script that can do without the function carries on.
- `tools/new-plugin.py --lua` writes the starter script this way.

## Never let a save stop the game

The card can be missing, full, locked or taken out. Wrap every call that
writes or reads the card in `pcall`, and play on without it:

```lua
local saved = pcall(file.save, "GAME.SAV", text)
```

`file.load` gives `nil` for a missing file, for a file that isn't a save,
and when there's no card, so check for `nil` before using what it gives.

## Write saves that last

- **Text, with a version first.** Vector Storm writes `VECTOR 1` on the
  first line, then its scores. When the format changes, the version
  changes, and an old save is read the old way or ignored.
- **Read with care.** `tonumber` gives `nil` for junk. Clamp what you
  read (a level past the last, a negative score) before using it.
- **Save at calm moments**: at game over, on a new high score, between
  levels. Never every frame. Card writes take time, and the time spent on
  the card doesn't count toward the 5 second limit, but the game stands
  still while it happens.
- **Room**: `file.save(name, text)` makes the file with room for 4000
  bytes the first time. It can't grow later. For more, give the room
  when it's first made: `file.save(name, text, 16000)`. A save that
  doesn't fit stops with "the save holds N bytes, and this is M". To
  grow one, delete it and save again with more room.
- **Only delete what the script made.** The rest of the card is the
  player's.

## A save that survives the power going off

`file.save` writes over the old save in place. A save of up to 504 bytes
fits in one sector of the card with its header, and is written in one
go: if the console is switched off in the middle, the card has the old
save or the new one. A longer save is written text first, then its
length, so a cut in between leaves the old length over text that's part
old, part new. (The Lua plugin up to 0.1.10 writes short saves that way
too.) For a high score that's no matter. For a long game or a bank of
credits, keep two copies, each with a count and a check, and write the
older one each time. A cut-short write then spoils only the copy being written, and
`load_game` finds the other. Each copy is 512 bytes, one sector of the
card, written in one go. It uses `file.create`, `file.write` and
`file.read`, which every Lua plugin has:

```lua
local SAVE, SLOT = "GAME.DAT", 512
local serial = 0

local function sum(s)
  local h = 0
  for i = 1, #s do h = (h * 31 + s:byte(i)) & 0x7FFFFFFF end
  return h
end

-- keeps text (up to SLOT - 24 bytes) in the copy not written last time
function save_game(text)
  if not pcall(file.create, SAVE, 2 * SLOT) then return false end
  local n = serial + 1
  local rec = string.format("%08x%08x%08x", n, #text, sum(text)) .. text
  if not pcall(file.write, SAVE, (n % 2) * SLOT, rec .. string.rep("\0", SLOT - #rec)) then return false end
  serial = n
  return true
end

-- the newer copy that's whole, or nil
function load_game()
  local best, text
  for slot = 0, 1 do
    local ok, rec = pcall(file.read, SAVE, slot * SLOT, SLOT)
    if ok and #rec == SLOT then
      local n, len, s = tonumber(rec:sub(1, 8), 16), tonumber(rec:sub(9, 16), 16), tonumber(rec:sub(17, 24), 16)
      if n and len and s and len <= SLOT - 24 then
        local t = rec:sub(25, 24 + len)
        if sum(t) == s and (not best or n > best) then best, text = n, t end
      end
    end
  end
  serial = best or 0
  return text
end
```

Call `load_game()` once in `init()` before the first `save_game()`, so
`serial` carries on from the card. With `lua/test/cartstub.lua`, a test
can spoil one copy in `cart.files` and check that the other comes back.

## The file itself

A save is `LSV1`, the text's length (4 bytes, low byte first), the text,
and zeros to the end of its room. `tools/lua-save.py FILE` prints what a
save holds, from a card or a test run:

```sh
tools/lua-save.py "/Volumes/CARD/My Game/GAME.SAV"
```

## Testing saves

- `lua/test/cartstub.lua` keeps the card in a table: `cart.start{card =
  false}` has no card, `cart.start{home_made = false}` has a card without
  the app's folder, and `cart.save_text(name)` reads a save back.
- An app made by `tools/new-plugin.py --lua --save NAME` has three tests
  in `test/run.sh` and `sim/test.sh`: a run with the folder (the save is
  checked after two runs), a run on a card without the folder, and a run
  with no card. `testing.md` has them.
