-- draw_test.lua: checks lines(), volume() and the quicker cls() and
-- rectfill() of Lua 0.1.10, on the cart or in the kit's simulator:
--   sim/lua.sh lua/test/draw_test.lua --run --headless --ms 3000
-- It leaves "draw test: N passed" (or what failed) in the menu's note.

local passed, failed = 0, {}
local function check(ok, what)
  if ok then passed = passed + 1 else failed[#failed + 1] = what end
end

-- the pixels in a box, as a string
local function grab(x, y, w, h)
  local t = {}
  for j = y, y + h - 1 do
    for i = x, x + w - 1 do t[#t + 1] = string.char(48 + pget(i, j)) end
  end
  return table.concat(t)
end

function init()
  -- cls() and rectfill() set every pixel they cover
  cls(RED)
  check(pget(0, 0) == RED and pget(255, 191) == RED and pget(131, 77) == RED, "cls(RED) fills the screen")
  cls()
  check(pget(0, 0) == BLACK and pget(255, 191) == BLACK, "cls() is black")
  rectfill(3, 5, 13, 4, CYAN)       -- across a tile's edge, not on the 8-pixel grid
  check(pget(3, 5) == CYAN and pget(15, 8) == CYAN, "rectfill covers its corners")
  check(pget(2, 5) == BLACK and pget(16, 5) == BLACK and pget(3, 4) == BLACK and pget(3, 9) == BLACK,
    "rectfill stays in its box")
  cls()
  rectfill(-5, -5, 10, 10, YELLOW)
  check(pget(0, 0) == YELLOW and pget(4, 4) == YELLOW and pget(5, 5) == BLACK, "rectfill off the edge")
  rectfill(250, 188, 20, 20, GREEN)
  check(pget(255, 191) == GREEN and pget(249, 191) == BLACK, "rectfill off the far edge")

  -- lines() against line() for the same shape
  cls()
  local D = {0, -5, 5, 0, 0, 5, -5, 0, 0, -5}
  lines(D, 40, 40, WHITE)
  line(140, 35, 145, 40, WHITE); line(145, 40, 140, 45); line(140, 45, 135, 40); line(135, 40, 140, 35)
  check(grab(34, 34, 13, 13) == grab(134, 34, 13, 13), "lines() draws what line() draws")
  -- turned a quarter: the same diamond
  cls()
  lines(D, 40, 40, WHITE, math.pi / 2)
  lines(D, 140, 40, WHITE)
  check(grab(34, 34, 13, 13) == grab(134, 34, 13, 13), "a diamond turned a quarter is the same")
  -- an arrow pointing right, turned a quarter, points down
  cls()
  local A = {8, 0, -4, 0}
  lines(A, 100, 100, WHITE, math.pi / 2)
  check(pget(100, 108) == WHITE and pget(100, 96) == WHITE and pget(108, 100) == BLACK, "turned clockwise")
  -- scale
  cls()
  lines({-2, 0, 2, 0}, 100, 50, WHITE, 0, 3)
  check(pget(94, 50) == WHITE and pget(106, 50) == WHITE and pget(107, 50) == BLACK, "scale 3")
  -- false lifts the pen, and a point on its own is a pixel
  cls()
  lines({0, 0, 10, 0, false, 0, 5, 10, 5, false, 20, 20}, 50, 50, GREEN)
  check(pget(50, 50) == GREEN and pget(60, 55) == GREEN, "two lines")
  check(pget(60, 52) == BLACK and pget(55, 52) == BLACK, "nothing joins them")
  check(pget(70, 70) == GREEN, "a point on its own")
  -- the colour is kept for the next call, as with line()
  cls()
  lines({0, 0, 3, 0}, 10, 10, MAGENTA)
  line(10, 20, 13, 20)
  check(pget(12, 20) == MAGENTA, "lines() sets the colour for the next call")
  -- mistakes
  check(not pcall(lines, {1, 2, 3}, 0, 0, WHITE), "an x with no y is a mistake")
  check(not pcall(lines, {1, 2, "3", 4}, 0, 0, WHITE), "a word in the list is a mistake")
  check(not pcall(lines, nil), "no list is a mistake")
  check(pcall(lines, {}, 0, 0, WHITE), "an empty list draws nothing")
  check(pcall(lines, {1e30, 0, -1e30, 5}, 0, 0, WHITE), "far off the screen is fine")

  -- volume()
  tone(1, 440, 15)
  check(pcall(volume, 1, 8), "volume() on a tone")
  noise(2, 15)
  check(pcall(volume, 4, 3), "volume() on the noise")
  check(not pcall(volume, 5, 3), "voice 5 is a mistake")
  check(not pcall(volume, 1, 16), "volume 16 is a mistake")
  mute()
  cls()
  local msg = #failed == 0 and ("draw test: " .. passed .. " passed")
    or ("draw test FAILED: " .. failed[1])
  menu_note(msg)
  print(msg, 8, 90, #failed == 0 and LIGHT_GREEN or RED)
  for i = 1, #failed do print(failed[i], 8, 100 + i * 9, RED) end
end

function draw() end
