-- sound.lua: for prove.sh, through dump.lua's MC_TRACE hook (it returns
-- dump.lua's frame and stop calls, as trace.lua does). It asks MAME for
-- devices' own streams (the samples each makes at its own rate, before
-- any mixing: the POKEY's through its RC filter at its clock, the
-- discrete sound's at the machine's rate) at each 50 Hz sound update,
-- and writes each as float32 to its file.
--   MC_SOUND=":pokey=/path/pokey.f32,:discrete=/path/discrete.f32"
local outs = {}
for tag, path in string.gmatch(assert(os.getenv("MC_SOUND"), "MC_SOUND"), "([^=,]+)=([^,]+)") do
  local dev = manager.machine.sounds[tag] or error("sound.lua: no " .. tag)
  dev.hook = true
  outs[#outs + 1] = { tag = tag, f = assert(io.open(path, "wb")) }
end
local stopped = false
emu.register_sound_update(function(t)
  if stopped then return end
  for _, o in ipairs(outs) do
    local c = t[o.tag] and t[o.tag][1]
    if c then
      local n, parts, i = #c, {}, 1
      while i <= n do
        local k = math.min(512, n - i + 1)
        parts[#parts + 1] = string.pack("<" .. string.rep("f", k), table.unpack(c, i, i + k - 1))
        i = i + k
      end
      o.f:write(table.concat(parts))
    end
  end
end)
local T = {}
function T.frame(n) end
function T.stop()
  if not stopped then
    stopped = true
    for _, o in ipairs(outs) do o.f:close() end
  end
end
return T
