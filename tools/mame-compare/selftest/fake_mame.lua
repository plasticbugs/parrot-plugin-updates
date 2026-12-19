-- fake_mame.lua -- just enough of MAME's Lua for dump.lua, around the
-- made-up board of selftest.desc (the same board as model.c), run by
-- lua_host: lua_host fake_mame.lua DUMP.LUA
--
-- Like MAME it calls frame_done once at time 0 first (as -debug does), runs
-- the autoboot script twice (as a soft reset does), and goes on for a frame
-- after exit (as MAME runs on a little), so dump.lua's guards are tested.
--
-- Like MAME it drops a write tap, or a frame notifier's subscription, once
-- Lua's collector takes the object that stands for it, and it collects
-- after every frame: a script that doesn't keep them loses them at once
-- (in MAME, a while later). register_frame_done keeps its function, as
-- MAME's does.
--
-- FAKE_MODE in the environment:
--   notifier  no emu.register_frame_done: dump.lua must use
--             emu.add_machine_frame_notifier (and keep its subscription)
--   gc        run the script once and 12 frames, then print how many calls
--             its kept and its dropped taps and notifiers got
-- FAKE_ROT: the screen's orientation ("90 flipx"; default 0).
-- FAKE_DEBUG=1: a debugger (manager.machine.debugger, as with -debug) that
-- does as MAME 0.288's does with the commands trace.lua gives it, and fails
-- on any other (FAKE_DEBUG_LOG: a file to log them in). It starts stopped,
-- and stopping at the first instruction shows the main CPU. A trace's
-- action and tracelog write to the trace of the CPU shown, with that CPU's
-- registers; dasm needs its CPU. Each traced CPU runs one instruction a
-- frame, "PC: nop". FAKE_UNSTEADY: a run tracing the sound CPU's registers
-- dumps another byte, as if MAME had run another way.
local dumplua = arg[1]
local mode = os.getenv("FAKE_MODE")
local frame_fns = {}                    -- register_frame_done's, kept
local subs = setmetatable({}, { __mode = "k" })   -- notifier subscriptions, held weakly
local exited = false
local now = { seconds = 0, attoseconds = 0 }
local function time_of(s, a)
  return { seconds = s, attoseconds = a, as_double = function(self) return self.seconds + self.attoseconds * 1e-18 end }
end

local function space(with_range)
  local mem = {}
  local taps = setmetatable({}, { __mode = "k" })  -- tap handles, held weakly
  local s = { mem = mem }
  function s:read_u8(a) return mem[a] or 0 end
  if with_range then
    function s:read_range(first, last, width)
      assert(width == 8)
      local t = {}
      for a = first, last do t[#t + 1] = string.char(mem[a] or 0) end
      return table.concat(t)
    end
  end
  function s:install_write_tap(first, last, name, cb)
    local h = { first = first, last = last, name = name, cb = cb }
    function h:remove() taps[self] = nil end
    taps[h] = true
    return h
  end
  function s:write_u8(a, v)             -- a CPU's write: the taps see it
    local live = {}
    for h in pairs(taps) do live[#live + 1] = h end
    table.sort(live, function(x, y) return x.name < y.name end)
    for _, h in ipairs(live) do
      if a >= h.first and a <= h.last then
        local r = h.cb(a, v, 0xff)
        assert(r == nil, "a tap returned a value (MAME would write it)")
      end
    end
    mem[a] = v
  end
  return s
end

local main_space, snd_space = space(true), space(false)
local regs = { main = { PC = 0, A = 0, CC = 0 }, snd = { PC = 0, SP = 0 } }
local regs_of = { [":maincpu"] = regs.main, [":audiocpu"] = regs.snd }
local function state(t)
  local st = {}
  for k in pairs(t) do st[k] = setmetatable({}, { __index = function(_, f) if f == "value" then return t[k] end end }) end
  return st
end
local pal = {}
local fields = {}
local function field(mask)
  local f = { mask = mask, v = 0 }
  function f:set_value(v) self.v = v end
  fields[#fields + 1] = f
  return f
end
local in0_fields = { ["P1 Button 1"] = field(0x01), ["P1 Button 2"] = field(0x02), ["Coin 1"] = field(0x80) }
local function in0()
  local v = 0
  for _, f in pairs(in0_fields) do if f.v ~= 0 then v = v | f.mask end end
  return v
end
local W, H = 6, 4
local cur = 0                           -- the frame running

-- the driver's save-state items, as MAME has them: the device's items
-- table gives each one's index ("0/" and the member's name), emu.item(index)
-- reads it
local items = {
  { name = "0/m_bank", size = 4, v = { 0 } },
  { name = "0/m_scroll", size = 1, v = { 0, 0, 0 } },
  { name = "0/m_words", size = 2, v = { 0, 0, 0, 0, 0 } },
}
local driver_items = {}
for i, it in ipairs(items) do driver_items[it.name] = 100 + i end
local item_type = {}
item_type.__index = item_type
function item_type:read(e) return self.it.v[e + 1] end
function item_type:read_block(offset, len)
  assert(self.it.size == 1, "read_block counts bytes: this fake only does 1-byte items")
  local t = {}
  for e = offset, offset + len - 1 do t[#t + 1] = string.char(self.it.v[e + 1]) end
  return table.concat(t)
end
local function emu_item(index)
  local it = items[index - 100]
  return setmetatable({ it = it, size = it.size, count = #it.v }, item_type)
end

-- the palette: 8 pens and 4 indirect colours, 0xAARRGGBB as MAME's rgb_t
-- (the alpha is 0xFF; 32-bit Lua wraps it, and dump.lua masks it off)
local pens, indirect = {}, {}
local palette = {
  entries = 8, indirect_entries = 4,
  pen_color = function(_, i) return 0xff000000 | pens[i + 1] end,
  indirect_color = function(_, i) return 0xff000000 | indirect[i + 1] end,
}

manager = { machine = {
  devices = {
    [":maincpu"] = { tag = ":maincpu", spaces = { program = main_space }, state = state(regs.main), items = {} },
    [":audiocpu"] = { tag = ":audiocpu", spaces = { program = snd_space }, state = state(regs.snd), items = {} },
    [":"] = { items = driver_items },
    [":palette"] = { items = { ["0/m_save_pen"] = 99 } },   -- (the device: no pen_color on it)
  },
  palettes = { [":palette"] = palette },
  memory = { shares = { [":palette"] = { read_u8 = function(_, a) return pal[a] or 0 end } } },
  ioport = { ports = { [":IN0"] = { fields = in0_fields } } },
  screens = { [":screen"] = { pixels = function()
    local t = {}
    for y = 0, H - 1 do
      for x = 0, W - 1 do
        t[#t + 1] = string.char((x * y + cur) & 0xff, (y * 40) & 0xff, (cur + x) & 0xff, 0xff)   -- B G R A
      end
    end
    return table.concat(t), W, H
  end, orientation = function()
    local rot = os.getenv("FAKE_ROT") or "0"
    return math.tointeger(tonumber(rot:match("^%d+"))), rot:find("flipx") ~= nil, rot:find("flipy") ~= nil
  end } },
  exit = function() exited = true end,
} }
setmetatable(manager.machine, { __index = function(_, k) if k == "time" then return time_of(now.seconds, now.attoseconds) end end })
emu = {
  item = emu_item,
  add_machine_frame_notifier = function(cb)
    local sub = { cb = cb }
    function sub:unsubscribe() subs[self] = nil end
    subs[sub] = true
    return sub
  end,
}
if mode ~= "notifier" then
  emu.register_frame_done = function(cb) frame_fns[#frame_fns + 1] = cb end
end

-- ---- the debugger (FAKE_DEBUG=1)
local debugger_step = function() end
if os.getenv("FAKE_DEBUG") == "1" then
  local devs = manager.machine.devices
  local d = { visible = devs[":maincpu"], exec = "stop" }
  local traces = {}                     -- tag -> { file, action }
  local logname = os.getenv("FAKE_DEBUG_LOG")
  local function log(text)
    if not logname then return end
    local f = assert(io.open(logname, "a"))
    f:write(text, "\n")
    f:close()
  end
  local function value(a, regs_now)     -- a debugger expression, as far as trace.lua uses them
    if a:match("^#%d+$") then return tonumber(a:sub(2)) end
    if a:match("^0x%x+$") then return tonumber(a:sub(3), 16) end
    local v = regs_now[a:upper()]
    if v == nil then error("fake debugger: " .. a .. " is no register of " .. d.visible.tag .. " (a bare number is hex, or a register)", 0) end
    return v
  end
  local function printf(fmt, args)      -- the debugger's tracelog: %d and %0NX
    local regs_now = regs_of[d.visible.tag]
    local k = 0
    return (fmt:gsub("\\n", "\n"):gsub("%%(0?%d*)([dX])", function(w, c)
      k = k + 1
      return string.format("%" .. w .. c, value(args[k] or error("fake debugger: too few arguments for " .. fmt, 0), regs_now))
    end))
  end
  local function split(text)            -- "a","b",{c,d}: at commas outside quotes and braces
    local out, cur, depth, q = {}, {}, 0, false
    for ch in text:gmatch(".") do
      if ch == '"' then q = not q end
      if not q and ch == "{" then depth = depth + 1 elseif not q and ch == "}" then depth = depth - 1 end
      if ch == "," and depth == 0 and not q then out[#out + 1] = table.concat(cur) cur = {} else cur[#cur + 1] = ch end
    end
    out[#out + 1] = table.concat(cur)
    return out
  end
  local function tracelog(params)
    local fmt = params[1]:match('^"(.*)"$') or error("fake debugger: tracelog needs a quoted format", 0)
    local args = {}
    for i = 2, #params do args[#args + 1] = params[i] end
    local t = traces[d.visible.tag]
    if t then t.file:write(printf(fmt, args)) end
  end
  local cmds = {}
  function cmds.trace(p)
    if p[1] == "off" then
      local t = traces[p[2]]
      if t then t.file:close() traces[p[2]] = nil end
      return
    end
    local tag = p[2] or error("fake debugger: trace FILE,CPU", 0)
    if not devs[tag] then error("fake debugger: no CPU " .. tag, 0) end
    if p[3] and p[3] ~= "" and p[3] ~= "noloop" then error("fake debugger: what flag is " .. p[3], 0) end
    local action = p[4] and (p[4]:match("^{tracelog (.*)}$") or error("fake debugger: an action that isn't one tracelog: " .. p[4], 0))
    traces[tag] = { file = assert(io.open(p[1], "w")), action = action and split(action) }
  end
  function cmds.tracelog(p) tracelog(p) end
  function cmds.dasm(p)
    if #p < 5 then error("fake debugger: dasm without its CPU reads the CPU shown: " .. table.concat(p, ","), 0) end
    if not devs[p[5]] then error("fake debugger: no CPU " .. p[5], 0) end
    local f = assert(io.open(p[1], "w"))
    f:write(string.format("dasm of %s from %s, %s bytes\n", p[5], p[2], p[3]))
    f:close()
  end
  local api = {}
  function api.command(_, c)
    log("command " .. c)
    local word, rest = c:match("^(%S+)%s*(.*)$")
    local fn = cmds[word] or error("fake debugger: trace.lua gave a command it shouldn't: " .. c, 0)
    fn(split(rest))
  end
  manager.machine.debugger = setmetatable({}, {
    __index = function(_, k)
      if k == "visible_cpu" then return d.visible end
      if k == "execution_state" then return d.exec end
      return api[k]
    end,
    __newindex = function(_, k, v)
      if k == "visible_cpu" then log("visible_cpu " .. v.tag) d.visible = v
      elseif k == "execution_state" then log("execution_state " .. v) d.exec = v
      else error("fake debugger: no " .. k, 0) end
    end,
  })
  -- a frame's instructions: one each, main CPU first
  debugger_step = function()
    if d.exec == "stop" then d.visible = devs[":maincpu"] d.exec = "run" end    -- (the first stop shows the main CPU)
    for _, tag in ipairs({ ":maincpu", ":audiocpu" }) do
      local t = traces[tag]
      if t then
        if t.action then tracelog(t.action) end
        t.file:write(string.format("%04X: nop\n", regs_of[tag].PC))
      end
    end
  end
end

local function frame_done()
  local live = {}
  for _, cb in ipairs(frame_fns) do live[#live + 1] = cb end
  for sub in pairs(subs) do live[#live + 1] = sub.cb end
  for _, cb in ipairs(live) do cb() end
  collectgarbage("collect")             -- (MAME's collector runs when it likes: here, every frame)
end

-- the board's frame: the sound CPU's writes and the main CPU's background
-- writes, then the state at its end
local function run_frame(f)
  debugger_step()
  cur = f
  for k = 0, 4 do
    now.seconds, now.attoseconds = f - 1, (k + 1) * 1000 + f
    local a = k < 4 and 0x4000 + k or 0x4010
    snd_space:write_u8(a, (f * 11 + k) & 0xff)
  end
  for k = 0, 2 do
    now.seconds, now.attoseconds = f - 1, (k + 1) * 2000 + f
    main_space:write_u8(0xc000 + ((f * 13 + k * 7) & 0x3f), (f * 29 + k) & 0xff)
  end
  for i = 0, 255 do main_space.mem[i] = (f * 7 + i * 13 + in0()) & 0xff end
  if os.getenv("FAKE_UNSTEADY") and (os.getenv("MC_TRACE_CPUS") or ""):find(":audiocpu=") then
    main_space.mem[0] = 0xee            -- (a run that goes another way: mame-trace.sh must see it)
  end
  for i = 0, 15 do main_space.mem[0x8000 + i] = ((f + i) ~ 0x5a) & 0xff end
  for i = 0, 63 do snd_space.mem[i] = (f * 3 + i) & 0xff end
  for i = 0, 15 do pal[i] = (f * 5 + i * 17) & 0xff end
  regs.main.PC, regs.main.A, regs.main.CC = (0x1000 + f * 3) & 0xffff, f & 0xff, 0x50 | (f & 0x0f)
  regs.snd.PC, regs.snd.SP = 0x2000 + f, 0x83ff - (f & 0xff)
  items[1].v[1] = f & 7
  for i = 0, 2 do items[2].v[i + 1] = (f * 3 + i) & 0xff end
  for i = 0, 4 do items[3].v[i + 1] = (f * 257 + i * 1000) & 0xffff end
  for i = 0, 7 do pens[i + 1] = ((f * 16 + i * 32) & 0xff) << 16 | ((i * 40) & 0xff) << 8 | ((f + i) & 0xff) end
  for i = 0, 3 do indirect[i + 1] = (i * 0x111111 + f) & 0xffffff end
  now.seconds, now.attoseconds = f, 0
end

if mode == "gc" then
  dofile(dumplua)
  for f = 1, 12 do run_frame(f) frame_done() end
  print(string.format("gc: kept tap %d, kept notifier %d, dropped tap %d, dropped notifier %d",
                      _G.kept_tap or 0, _G.kept_frame or 0, _G.dropped_tap or 0, _G.dropped_frame or 0))
  return
end

dofile(dumplua)
dofile(dumplua)                         -- (a soft reset: the guard keeps it to one set-up)
local n_set = #frame_fns
for _ in pairs(subs) do n_set = n_set + 1 end
assert(n_set == 1, "dump.lua set up " .. n_set .. " frame callbacks")

frame_done()                            -- (-debug's call at time 0)
local f = 0
local after_exit = 0
while after_exit < 2 do
  f = f + 1
  run_frame(f)
  frame_done()
  if f == 3 then frame_done() end       -- (a second call at the same time is no frame)
  if exited then after_exit = after_exit + 1 end
end
print(string.format("fake_mame: exit asked at frame %d, one more frame run", f - 1))
