-- seed.lua: math.random's first numbers, in a note. On the cart the
-- runtime seeds it at each start with 64 bits from the chip's random
-- number generator (lua/port.c). lua/test/run.sh runs this with LUA_SEED
-- (and LUA_SEED2) set, the seed on a computer: the same seed must give the
-- same numbers, and another seed others.
local t = {}
for i = 1, 4 do t[i] = math.random(0, 999999) end
menu_note("random " .. table.concat(t, " "))
function update() end
function draw() cls() end
