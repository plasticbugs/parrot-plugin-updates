-- tools/mame/heal.lua: tools/mame-heal.sh's MAME script. It is the cart
-- behind MAME's ColecoVision, as replay.lua is for the frame kernel (a
-- list at $9000, $C000 in older kernels, for each read of $FFF0 | seq), with two of the console's
-- troubles added:
--
--   HEAL_RERUN=a,b,k  from list a to list b, each k-th frame start gets
--                     the last list again instead of the next, as the cart
--                     does when the plugin is late
--   HEAL_HIT=n        at list n's start, the VDP gets what a byte read
--                     wrong off the bus can do: the border green (R7), the
--                     pattern table moved (R4), the sprite table's end
--                     ($1B00) gone, and wrong names, patterns and colours
--
-- At the end it leaves OUT/vram.bin (the VDP's 16K) and OUT/regs.txt (the
-- registers as the VDP's port last set them), and prints a "heal:" line.
-- From the Galaga plugin's test. MAME runs headless (tools/mame-heal.sh):
-- never a window.
if heal_loaded then return end
heal_loaded = true

local out = assert(os.getenv("OUT"), "OUT")
local f = assert(io.open(assert(os.getenv("PC_LISTS"), "PC_LISTS"), "rb"))
local data = f:read("a")
f:close()
local lists, p = {}, 1
while p + 8 <= #data do
  local kind, full, seq, len = string.unpack("<BBBI2", data, p)
  assert(kind == string.byte("F"), "heal.lua: lists for the frame kernel only")
  lists[#lists + 1] = data:sub(p + 9, p + 8 + len)
  p = p + 9 + len
end
local ra, rb, rk = 0, -1, 1
local rr = os.getenv("HEAL_RERUN")
if rr and rr ~= "" then
  ra, rb, rk = rr:match("(%d+),(%d+),(%d+)")
  ra, rb, rk = tonumber(ra), tonumber(rb), tonumber(rk)
end
local hit_at = tonumber(os.getenv("HEAL_HIT") or "") or -1

local cpu = manager.machine.devices[":maincpu"]
local prog, iosp = cpu.spaces["program"], cpu.spaces["io"]
-- where the frame kernel takes its list: LD HL,LIST after the frame start's
-- seq select (OR $F0, LD L,A, LD A,(HL)); $9000 now, $C000 in older kernels
local function frames_list_at()
  for a = 0x8000, 0x8400 do
    if prog:read_u8(a) == 0xF6 and prog:read_u8(a + 1) == 0xF0 and prog:read_u8(a + 2) == 0x6F
       and prog:read_u8(a + 3) == 0x7E and prog:read_u8(a + 4) == 0x21 then
      return prog:read_u8(a + 5) | prog:read_u8(a + 6) << 8
    end
  end
  return 0xC000
end
-- the cart's reads: the selects ($FF80+) and the list (4K at $9000, or $C000-$FF7F)
local function install_cart(name, fn)
  local at = frames_list_at()
  if at == 0xC000 then return { prog:install_read_tap(0xC000, 0xFFFF, name, fn) }, at end
  return { prog:install_read_tap(0xFF80, 0xFFFF, name, fn), prog:install_read_tap(at, at + 0x0FFF, name .. "_list", fn) }, at
end
local regs, latch, first = {}, 0, 0
for r = 0, 7 do regs[r] = 0 end
local at, starts, reruns = 0, 0, 0
local bytes = "\0\0"
local finished, linger = false, nil

local function finish()
  if finished then return end
  finished = true
  local vs = manager.machine.devices[":tms9928a"].spaces["vram"]
  local t = {}
  for a = 0, 0x3FFF do t[#t + 1] = string.char(vs:read_u8(a)) end
  local vf = assert(io.open(out .. "/vram.bin", "wb"))
  vf:write(table.concat(t))
  vf:close()
  local rf = assert(io.open(out .. "/regs.txt", "w"))
  for r = 0, 7 do rf:write(string.format("%02X\n", regs[r])) end
  rf:close()
  print(string.format("heal: %d lists, %d run again, %s", at, reruns, hit_at > 0 and "hit at list " .. hit_at or "no hit"))
  manager.machine:exit()
end

-- the VDP's control port, as the chip takes it: a first byte, then a
-- second; a second with bit 7 set writes a register. A data access or a
-- status read starts again at a first byte.
heal_ctl = iosp:install_write_tap(0xBF, 0xBF, "heal_ctl", function(offset, d, mask)
  if latch == 0 then
    first, latch = d, 1
  else
    latch = 0
    if d & 0x80 ~= 0 then regs[d & 7] = first end
  end
end)
heal_dat = iosp:install_write_tap(0xBE, 0xBE, "heal_dat", function(offset, d, mask) latch = 0 end)
heal_st = iosp:install_read_tap(0xBF, 0xBF, "heal_st", function(offset, d, mask) latch = 0 end)

local function vdp_write(addr, values)
  iosp:write_u8(0xBF, addr & 0xFF)
  iosp:write_u8(0xBF, (addr >> 8) | 0x40)
  for _, v in ipairs(values) do iosp:write_u8(0xBE, v) end
end

-- (between lists: the kernel has read the VDP's status, so its port takes a first byte)
local function hit()
  iosp:write_u8(0xBF, 0x02)
  iosp:write_u8(0xBF, 0x87)       -- R7: a green border
  iosp:write_u8(0xBF, 0x00)
  iosp:write_u8(0xBF, 0x84)       -- R4: the three thirds all take the first's patterns: garbage
  vdp_write(0x1B00, { 0x40 })     -- sprites on
  vdp_write(0x1850, { 0x00, 0x00, 0xFF, 0x17 })               -- names
  vdp_write(0x1A80, { 0x33 })
  vdp_write(0x0900, { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 })   -- patterns
  vdp_write(0x2C40, { 0xF2, 0xF2, 0xF2, 0x2F })               -- colours: green and white
  vdp_write(0x3400, { 0x5F })
end

local LIST_AT
local function heal_read(offset, d, mask)
  if offset >= 0xFFF0 then        -- a frame starts: its list
    starts = starts + 1
    if at > 0 and at >= ra and at <= rb and starts % rk == 0 then
      reruns = reruns + 1         -- no new list: the last one again
    elseif at < #lists then
      at = at + 1
      bytes = lists[at]
      if at == hit_at then hit() end
    else
      bytes = "\0\0"
      linger = (linger or 20) - 1
      if linger == 0 then finish() end
    end
    return 0xFF
  elseif offset >= 0xFF80 then
    return 0xFF                   -- the controllers' reports
  end
  return bytes:byte(offset - LIST_AT + 1) or 0
end
heal_cart, LIST_AT = install_cart("heal_cart", heal_read)
