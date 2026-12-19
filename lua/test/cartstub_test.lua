-- cartstub_test.lua: lua/test/cartstub.lua, checked in the cart's Lua on
-- this computer (lua/test/run.sh host: tools/lua32.sh runs it with
-- LUA_SEED=1). It runs scripts/api.lua, the runtime's check of its
-- functions, which must pass as it does on the cart; plays snake.lua to
-- its first apple and checks the save; and checks the card's rules, the
-- clash count and the sprites on a row.
local here = arg[0]:match("^(.*)/[^/]*$") or "."
local cart = require("cartstub")
local passed = 0
local function check(what, ok, more)
  if not ok then error("cartstub_test: " .. what .. (more and (": " .. tostring(more)) or ""), 2) end
  passed = passed + 1
end

-- api.lua, with no card (as lua/test/run.sh runs it): every check
cart.start{card = false}
cart.load(here .. "/scripts/api.lua")
check("api.lua", cart.note == "api 80 passed", cart.note)
cart.step()
check("api.lua draws", cart.pixel(8, 8) == WHITE or cart.pixel(9, 8) == WHITE)

-- snake.lua with a card: fire starts it, up then right takes it to the
-- first apple (LUA_SEED=1 puts it at 29, 7), and the wall ends the game
local function play(f)
  return {fire = f == 6, up = f == 12, right = f == 40}
end
cart.start{home = "/Snake"}
cart.load(here .. "/../examples/snake.lua").run(300, play)
check("snake's note", cart.note == "Snake: 1 points", cart.note)
check("snake's save", cart.save_text("SNAKE.SAV") == "1", cart.save_text("SNAKE.SAV"))
check("snake's save on the card", cart.files["/Snake/SNAKE.SAV"] ~= nil)
check("snake draws in two colours a run", cart.clash.runs == 0, cart.clash.first)
check("snake's sounds", cart.sounds > 0 and cart.voice[4] and cart.voice[4][1] == "noise")
-- again: it reads its best score back
cart.load(here .. "/../examples/snake.lua")
check("snake reads its save", cart.save_text("SNAKE.SAV") == "1")

-- no card, and a card without the app's folder: snake plays the same and
-- saves nothing (its file.save is in a pcall)
cart.start{home = "/Snake", card = false}
cart.load(here .. "/../examples/snake.lua").run(300, play)
check("no card: the note", cart.note == "Snake: 1 points", cart.note)
check("no card: no save", next(cart.files) == nil)
cart.start{home = "/Snake", home_made = false}
cart.load(here .. "/../examples/snake.lua").run(300, play)
check("no folder: the note", cart.note == "Snake: 1 points", cart.note)
check("no folder: no save", cart.files["/Snake/SNAKE.SAV"] == nil)

-- the card's rules
cart.start{home = "/Game", home_made = false}
check("save without the folder", not pcall(file.save, "X.SAV", "x"))
check("mkdir makes the home", file.mkdir() == true and cart.folders["/Game"])
check("mkdir again", file.mkdir() == false)
file.save("X.SAV", "hello", 10)
check("load", file.load("X.SAV") == "hello")
check("a save's size", file.size("X.SAV") == 18)
check("a save too big", not pcall(file.save, "X.SAV", string.rep("y", 11)))
check("load of nothing", file.load("NONE.SAV") == nil)
check("create", file.create("D.BIN", 4) == true and file.create("D.BIN", 4) == false)
file.write("D.BIN", 1, "AB")
check("write and read", file.read("D.BIN") == "\0AB\0" and file.read("D.BIN", 1, 2) == "AB")
check("delete", file.delete("D.BIN") == true and file.delete("D.BIN") == false)
check("mkdir where a file is", not pcall(file.mkdir, "X.SAV"))
check("list", #file.list() == 1 and file.list()[1].name == "X.SAV")
cart.start{card = false}
check("no card: load", file.load("X.SAV") == nil and file.size("X.SAV") == nil)
check("no card: mkdir", not pcall(file.mkdir))
check("no card: save", not pcall(file.save, "X.SAV", "x"))

-- the screen: clash.lua puts red and blue on black in one 8-pixel run
cart.start{}
cart.load(here .. "/scripts/clash.lua").run(2)
check("clash found", cart.clash.runs >= 1 and cart.clash.first:find("x 16 to 23, y 40", 1, true), cart.clash.first)
-- text as blocks counts a clash the font might miss: a letter's box on a
-- run that has two colours already
cart.start{text = "blocks"}
rectfill(0, 0, 4, 8, RED)
print("i", 2, 0, WHITE)
cart.step()
check("blocks: text over two colours", cart.clash.runs == 7, cart.clash.runs)
-- what the script returns is cart.game
cart.start{}
cart.load(here .. "/scripts/clash.lua")
check("cart.game", cart.game == nil)
-- and lines() turns its points clockwise
cart.start{}
lines({0, 0, 10, 0}, 100, 100, WHITE, math.pi / 2)
check("lines turned", cart.pixel(100, 110) == WHITE and cart.pixel(110, 100) == BLACK)

-- a plugin built without PADS: pad() stops the script, as on the cart
cart.start{features = {"KEYBOARD"}}
check("pad without PADS", not pcall(pad, 1))
check("key with KEYBOARD", key("a") == false)

-- sprites: a fifth on a row is counted
cart.start{}
shape(1, {"########", "########", "########", "########", "########", "########", "########", "########"})
for n = 1, 5 do sprite(n, n * 20, 50, 1, RED) end
cart.step()
check("five sprites on a row", cart.sprites_over == 8, cart.sprites_over)

cart.say("cartstub test: " .. passed .. " passed")
