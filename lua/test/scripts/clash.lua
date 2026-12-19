-- clash.lua: red and blue on black in one group of 8 pixels, three colours
-- where the console shows two. lua/test/run.sh looks for the line that says
-- where. The text on the blue panel beside it is clean.
local drawn = false

function draw()
  if drawn then return end
  drawn = true
  cls()
  pset(16, 40, RED)
  pset(17, 40, BLUE)
  rectfill(32, 40, 8, 8, BLUE)
  print("gy", 32, 40, YELLOW)
end
