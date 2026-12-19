-- tools/mame-compare/dump.lua: MAME's side of a compare (README.md).
-- mame-dump.sh runs it in a headless MAME as the -autoboot_script. At each
-- frame's end (frame_done, at the VBLANK start) it writes, as the
-- description file says:
--   MC_OUT/mame.dump  a record a frame: the magic (4 bytes), the frame
--                     (u32), then each range, share, regs, item, palette
--                     and rebuilt part in the description's order
--                     (registers and items little-endian, colours R G B)
--   MC_OUT/mame.pix   every Nth frame's screen:pixels(): the frame (u32),
--                     width and height (u16), then B G R A a pixel
--   MC_OUT/mame.taps  each write to a tap's addresses as it is made: its
--                     name, the frames done before it, the address, the
--                     data, and the machine time (seconds, attoseconds)
--   MC_OUT/mame.done  "frames N" once the last frame is written
--   MC_OUT/mame.rot   how MAME turns the screen's pictures to show them
--                     ("rot 180"), for pix2png.py and png256.py
-- and applies the input script's events for that frame. The environment:
-- MC_DESC (the description), MC_OUT, MC_FRAMES, MC_SCRIPT, MC_PIXEVERY, and
-- MC_TRACE for traces (trace.lua, through mame-trace.sh).
--
-- Script lines are "frame name hex": the description's input of that name
-- (its fields by mask), or a port's tag (every field of the port by its
-- mask). A digital field is pressed when the value has a bit of its mask
-- set (ff presses every field of an input), whatever level the board
-- reads. An analog field (a wheel, a pedal, a dial) takes the value
-- itself, which MAME clamps to the field's range. They are held from that
-- frame on. An event on frame n
-- is set in frame n's frame_done, so the game first reads it in frame n+1:
-- a model applies it after running frame n.
--
-- MAME runs an autoboot script again on a soft reset, and its taps and
-- frame_done callback are still there, so all of it is set up once.
--
-- MAME drops a tap, or a subscription from emu.add_machine_frame_notifier,
-- when Lua's garbage collector takes the object that stands for it: a
-- local that goes out of scope stops the callbacks a while later, at no
-- particular frame. Everything is kept in the global _G.mc_keep.
-- (emu.register_frame_done keeps its function itself.)
if not _G.mc_dump then
  _G.mc_dump = true

  local function fail(msg) error("dump.lua: " .. msg, 0) end
  local function getenv(k) local v = os.getenv(k) if v == "" then v = nil end return v end
  local descname = getenv("MC_DESC") or fail("MC_DESC is the description file")
  local outdir = getenv("MC_OUT") or fail("MC_OUT is the folder for the files")
  local scriptname = getenv("MC_SCRIPT")

  -- ---- the description (README.md "The description"); compare.py reads it the same way
  local desc = { magic = "MCFR", screen = ":screen", frames = 600, pixevery = 0, fps = 60,
                 parts = {}, inputs = {}, taps = {} }
  local function int(s, what)
    local v = math.tointeger(tonumber(s or ""))
    if not v then fail(descname .. ": " .. what .. " is not a whole number: " .. tostring(s)) end
    return v
  end
  local lineno = 0
  for line in io.lines(descname) do
    lineno = lineno + 1
    line = line:gsub("#.*$", "")
    local word, rest = line:match("^%s*(%S+)%s*(.-)%s*$")
    if word then
      local name
      if rest:sub(1, 1) == '"' then
        name, rest = rest:match('^"([^"]*)"%s*(.*)$')
        if not name then fail(descname .. ":" .. lineno .. ": a name's closing quote") end
      end
      local a = {}
      for w in rest:gmatch("%S+") do a[#a + 1] = w end
      local at = descname .. ":" .. lineno
      if word == "system" then desc.system = a[1]
      elseif word == "magic" then
        if not a[1] or #a[1] ~= 4 then fail(at .. ": the magic is 4 characters") end
        desc.magic = a[1]
      elseif word == "screen" then desc.screen = a[1]
      elseif word == "frames" then desc.frames = int(a[1], "frames")
      elseif word == "pixevery" then desc.pixevery = int(a[1], "pixevery")
      elseif word == "fps" then desc.fps = tonumber(a[1]) or fail(at .. ": fps")
      elseif word == "frames_by_time" then desc.by_time = tonumber(a[1]) or fail(at .. ": frames_by_time is seconds")
      elseif word == "range" or word == "share" then
        -- range "name" CPU SPACE FIRST LAST / share "name" TAG FIRST LAST
        local p = { kind = word, name = name or (word .. " " .. (a[1] or "")) }
        if word == "range" then p.cpu, p.space, p.first, p.last = a[1], a[2], int(a[3], "first"), int(a[4], "last")
        else p.tag, p.first, p.last = a[1], int(a[2], "first"), int(a[3], "last") end
        if p.last < p.first then fail(at .. ": last before first") end
        p.size = p.last - p.first + 1
        desc.parts[#desc.parts + 1] = p
      elseif word == "regs" then
        -- regs "name" CPU REG:BYTES ...
        local p = { kind = "regs", name = name or ("regs " .. (a[1] or "")), cpu = a[1], regs = {}, size = 0 }
        for i = 2, #a do
          local r, n = a[i]:match("^([^:]+):(%d)$")
          n = math.tointeger(tonumber(n or ""))
          if not r or (n ~= 1 and n ~= 2 and n ~= 4) then fail(at .. ": a register is NAME:1, NAME:2 or NAME:4, not " .. a[i]) end
          p.regs[#p.regs + 1] = { r, n }
          p.size = p.size + n
        end
        desc.parts[#desc.parts + 1] = p
      elseif word == "input" then
        -- input NAME PORT MASK ...
        local masks = {}
        for i = 3, #a do masks[#masks + 1] = int(a[i], "a mask") end
        if not a[2] or #masks == 0 then fail(at .. ": input NAME PORT MASK ...") end
        desc.inputs[a[1]] = { port = a[2], masks = masks }
      elseif word == "tap" then
        -- tap NAME CPU SPACE FIRST LAST (NAME one word: it starts each line of the log)
        if not a[5] then fail(at .. ": tap NAME CPU SPACE FIRST LAST") end
        desc.taps[#desc.taps + 1] = { name = a[1], cpu = a[2], space = a[3], first = int(a[4], "first"), last = int(a[5], "last") }
      elseif word == "item" then
        -- item "name" TAG ITEM FIRST LAST [BYTES]: entries of a save-state item
        if not a[4] then fail(at .. ": item \"name\" TAG ITEM FIRST LAST [BYTES]") end
        local p = { kind = "item", name = name or ("item " .. a[2]), tag = a[1], item = a[2],
                    first = int(a[3], "first"), last = int(a[4], "last"), bytes = int(a[5] or "1", "bytes") }
        if p.bytes ~= 1 and p.bytes ~= 2 and p.bytes ~= 4 and p.bytes ~= 8 then fail(at .. ": an entry is 1, 2, 4 or 8 bytes") end
        if p.last < p.first then fail(at .. ": last before first") end
        p.n = p.last - p.first + 1
        p.size = p.n * p.bytes
        desc.parts[#desc.parts + 1] = p
      elseif word == "palette" then
        -- palette "name" TAG FIRST LAST [indirect]: pens' colours, R G B each
        if not a[3] then fail(at .. ": palette \"name\" TAG FIRST LAST [indirect]") end
        if a[4] and a[4] ~= "indirect" then fail(at .. ": what is " .. a[4] .. "?") end
        local p = { kind = "palette", name = name or ("palette " .. a[1]), tag = a[1],
                    first = int(a[2], "first"), last = int(a[3], "last"), indirect = a[4] == "indirect" }
        if p.last < p.first then fail(at .. ": last before first") end
        p.size = 3 * (p.last - p.first + 1)
        desc.parts[#desc.parts + 1] = p
      elseif word == "rebuilt" then
        -- rebuilt "name" TAP FIRST LAST [FILL]: the last byte the tap saw written to each address
        if not a[3] then fail(at .. ": rebuilt \"name\" TAP FIRST LAST [FILL]") end
        local p = { kind = "rebuilt", name = name or ("rebuilt " .. a[1]), tap = a[1],
                    first = int(a[2], "first"), last = int(a[3], "last"), fill = int(a[4] or "0", "the fill") }
        if p.last < p.first then fail(at .. ": last before first") end
        p.size = p.last - p.first + 1
        desc.parts[#desc.parts + 1] = p
      else fail(at .. ": what is " .. word .. "?") end
    end
  end
  local frames = math.tointeger(tonumber(getenv("MC_FRAMES") or "")) or desc.frames
  local pixevery = math.tointeger(tonumber(getenv("MC_PIXEVERY") or "")) or desc.pixevery

  local machine = manager.machine
  local devices = machine.devices
  _G.mc_keep = {}                       -- (every tap and subscription: see the top)
  local function device(tag) return devices[tag] or fail("no device " .. tostring(tag)) end
  local function space_of(cpu, name)
    local s = device(cpu).spaces[name]
    if not s then fail("no space " .. tostring(name) .. " on " .. cpu) end
    return s
  end

  -- ---- the parts' readers, a string each. A read goes through the bus as
  -- the CPU's would, handlers and all, in the description's order.
  local readers = {}
  for i, p in ipairs(desc.parts) do
    if p.kind == "range" then
      local s = space_of(p.cpu, p.space)
      local ok, rr = pcall(function() return s.read_range end)
      if ok and rr then
        readers[i] = function() return s:read_range(p.first, p.last, 8) end
      else
        readers[i] = function()
          local t = {}
          for a = p.first, p.last do t[#t + 1] = string.char(s:read_u8(a)) end
          return table.concat(t)
        end
      end
    elseif p.kind == "share" then
      local sh = machine.memory.shares[p.tag] or fail("no share " .. p.tag)
      readers[i] = function()
        local t = {}
        for a = p.first, p.last do t[#t + 1] = string.char(sh:read_u8(a)) end
        return table.concat(t)
      end
    elseif p.kind == "item" then
      -- a save-state item (what the driver or device keeps with save_item):
      -- the device's items table names them ("0/m_scroll"), emu.item reads
      -- them. Looked up once: the items table is slow to build.
      local items = device(p.tag).items
      local index = items[p.item] or items["0/" .. p.item]
      if not index then
        local names = {}
        for k in pairs(items) do names[#names + 1] = k end
        table.sort(names)
        fail("no item " .. p.item .. " on " .. p.tag .. " (it has " .. table.concat(names, " ") .. ")")
      end
      local it = emu.item(index)
      if it.size ~= p.bytes then
        fail(string.format("%s on %s is %d bytes an entry: item \"%s\" %s %s %d %d %d", p.item, p.tag, it.size,
                           p.name, p.tag, p.item, p.first, p.last, it.size))
      end
      if p.last >= it.count then fail(string.format("%s on %s has %d entries, not %d", p.item, p.tag, it.count, p.last + 1)) end
      if p.bytes == 1 then
        readers[i] = function() return it:read_block(p.first, p.n) end
      else
        local fmt = "<I" .. p.bytes
        readers[i] = function()
          local t = {}
          for e = p.first, p.last do t[#t + 1] = string.pack(fmt, it:read(e)) end
          return table.concat(t)
        end
      end
    elseif p.kind == "palette" then
      -- a palette is machine.palettes[TAG], not the device of that tag (no
      -- pen_color there) and not the screen's
      local pal = machine.palettes[p.tag] or fail("no palette " .. p.tag .. " in manager.machine.palettes")
      local n = p.indirect and pal.indirect_entries or pal.entries
      if p.last >= n then fail(string.format("%s has %d %s, not %d", p.tag, n, p.indirect and "indirect colours" or "pens", p.last + 1)) end
      readers[i] = function()
        local t = {}
        for e = p.first, p.last do
          local c = p.indirect and pal:indirect_color(e) or pal:pen_color(e)
          t[#t + 1] = string.pack(">I3", c & 0xffffff)
        end
        return table.concat(t)
      end
    elseif p.kind == "rebuilt" then
      -- the image the tap's writes make (filled in below, as they come)
      p.img = {}
      for a = 1, p.size do p.img[a] = p.fill & 0xff end
      readers[i] = function()
        local t = {}
        for a = 1, p.size, 4096 do t[#t + 1] = string.char(table.unpack(p.img, a, math.min(a + 4095, p.size))) end
        return table.concat(t)
      end
    else
      local st = device(p.cpu).state
      for _, r in ipairs(p.regs) do if not st[r[1]] then fail("no register " .. r[1] .. " on " .. p.cpu) end end
      readers[i] = function()
        local t = {}
        for _, r in ipairs(p.regs) do
          local v = st[r[1]].value
          if r[2] < 4 then v = v & ((1 << (8 * r[2])) - 1) end
          t[#t + 1] = string.pack("<I" .. r[2], v)
        end
        return table.concat(t)
      end
    end
  end

  -- ---- the inputs: the script's events by frame
  local ports = machine.ioport.ports
  local setters = {}                    -- name -> function(v)
  for nm, inp in pairs(desc.inputs) do
    local port = ports[inp.port] or fail("no port " .. inp.port)
    local by_mask = {}
    for _, f in pairs(port.fields) do
      for _, m in ipairs(inp.masks) do if f.mask == m and not by_mask[m] then by_mask[m] = f end end
    end
    for _, m in ipairs(inp.masks) do
      if not by_mask[m] then fail(string.format("no field %02X on %s", m, inp.port)) end
    end
    setters[nm] = function(v)
      for m, f in pairs(by_mask) do
        if f.is_analog then f:set_value(v) else f:set_value((v & m) ~= 0 and 1 or 0) end
      end
    end
  end
  local function setter(nm)
    if setters[nm] then return setters[nm] end
    local port = nm:sub(1, 1) == ":" and ports[nm]
    if not port then fail("the script names " .. nm .. ": not an input or a port") end
    setters[nm] = function(v)
      for _, f in pairs(port.fields) do
        if f.is_analog then
          local m, sh = f.mask, 0                     -- the field's bits of v, moved down
          while m ~= 0 and m & 1 == 0 do m = m >> 1; sh = sh + 1 end
          f:set_value((v & f.mask) >> sh)
        else
          f:set_value((v & f.mask) ~= 0 and 1 or 0)
        end
      end
    end
    return setters[nm]
  end
  local events = {}
  if scriptname then
    for line in io.lines(scriptname) do
      local f, nm, v = line:match("^%s*(%d+)%s+(%S+)%s+(%x+)")
      if f then
        f = math.tointeger(tonumber(f))
        events[f] = events[f] or {}
        table.insert(events[f], { setter(nm), tonumber(v, 16) })
      end
    end
  end

  local function open(name) return assert(io.open(outdir .. "/" .. name, "wb")) end
  local out = open("mame.dump")
  local pix = pixevery > 0 and open("mame.pix")
  local screen = pixevery > 0 and (machine.screens[desc.screen] or fail("no screen " .. desc.screen))
  if screen and screen.orientation then
    -- the screen's bitmap is as the board draws it; MAME turns it by the
    -- system's ROT (and the screen's own flags) to show it: the angle
    -- clockwise, then a mirror of the turned picture
    local rot, flipx, flipy = screen:orientation()
    local r = open("mame.rot")
    r:write(string.format("rot %d%s%s\n", rot, flipx and " flipx" or "", flipy and " flipy" or ""))
    r:close()
  end
  local tracer = getenv("MC_TRACE") and dofile(getenv("MC_TRACE"))
  local n = 0                           -- frames written
  local done = false                    -- (MAME runs on a little after exit: nothing more is written)

  -- ---- the taps: every write to their addresses, with the machine time
  -- inside the write (MAME's CPU counts each bus cycle as it makes it), and
  -- the rebuilt parts' images. The callback returns nothing: MAME would
  -- write what it returned.
  local images = {}                     -- tap name -> its rebuilt parts
  for _, p in ipairs(desc.parts) do
    if p.kind == "rebuilt" then
      local t
      for _, x in ipairs(desc.taps) do if x.name == p.tap then t = x end end
      if not t then fail("rebuilt \"" .. p.name .. "\" names no tap " .. p.tap) end
      if p.first < t.first or p.last > t.last then
        fail(string.format("rebuilt \"%s\": %04X-%04X isn't inside the tap %s's %04X-%04X", p.name, p.first, p.last, t.name, t.first, t.last))
      end
      images[p.tap] = images[p.tap] or {}
      table.insert(images[p.tap], p)
    end
  end
  local taplog = #desc.taps > 0 and open("mame.taps")
  _G.mc_keep.taps = {}
  for _, t in ipairs(desc.taps) do
    local s = space_of(t.cpu, t.space)
    local tname, img = t.name, images[t.name] or {}
    _G.mc_keep.taps[#_G.mc_keep.taps + 1] = s:install_write_tap(t.first, t.last, "mc_" .. tname, function(offset, data, mask)
      if done then return end
      local d = data & mask & 0xff
      for _, p in ipairs(img) do
        if offset >= p.first and offset <= p.last then p.img[offset - p.first + 1] = d end
      end
      local tm = machine.time
      taplog:write(string.format("%s %d %04X %02X %d %d\n", tname, n, offset, d, tm.seconds, tm.attoseconds))
    end)
  end
  if tracer then tracer.frame(0) end    -- (a trace from power on starts here)

  -- ---- each frame. With -debug, MAME calls frame_done once at time 0 as
  -- well: a call before 1 ms, or a second one at the same time, is not a frame.
  local last_t
  local function next_frame()
    local t = machine.time:as_double()
    if desc.by_time then
      local k = math.floor(t / desc.by_time + 0.5)
      if k <= n then return nil end
      return k
    end
    if t < 0.001 or t == last_t then return nil end
    last_t = t
    return n + 1
  end

  local function on_frame()
    if done then return end
    local k = next_frame()
    if not k then return end
    n = k
    if pix and n % pixevery == 0 then
      local px, w, h = screen:pixels()
      pix:write(string.pack("<I4I2I2", n, w or 0, h or 0), px)
    end
    for _, e in ipairs(events[n] or {}) do e[1](e[2]) end
    if tracer then tracer.frame(n) end
    local t = { desc.magic, string.pack("<I4", n) }
    for i = 1, #readers do t[#t + 1] = readers[i]() end
    out:write(table.concat(t))
    if n >= frames then
      done = true
      out:close()
      if pix then pix:close() end
      if taplog then taplog:close() end
      if tracer then tracer.stop() end
      local d = open("mame.done")
      d:write(string.format("frames %d\n", n))
      d:close()
      machine:exit()
    end
  end
  -- (register_frame_done keeps its function; a frame notifier's
  -- subscription is kept here, or the collector ends it)
  if emu.register_frame_done then
    emu.register_frame_done(on_frame)
  else
    _G.mc_keep.frame = emu.add_machine_frame_notifier(on_frame)
  end
end
