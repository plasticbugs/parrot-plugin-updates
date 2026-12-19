-- wsglog.lua -- lib/wsg's proof (prove.sh runs it): a Namco WSG's writes,
-- and the CUS30's wave RAM writes and register 5 reads, each with MAME's
-- sample index at it (machine time x 192,000, as the chip's stream counts
-- it), and the chip's own output (its stream, before the route gain). For
-- galaga, mappy, mspacman or rthunder. WSG_OUT is the folder for log.txt
-- and samples.f32; WSG_COIN the frame a coin goes in (a start 2 s later,
-- then the fire button now and then); WSG_PROBE=1 adds pokes of its own.
if wsglog_started then return end
wsglog_started = true
local out = os.getenv("WSG_OUT") or "."
local m = manager.machine
local game = m.system.name
local log = io.open(out .. "/log.txt", "w")
local slog = io.open(out .. "/samples.f32", "wb")
local function now() return m.time:as_ticks(192000) end
local function tapw(cpu, lo, hi, f) local sp = m.devices[cpu].spaces["program"]; wsglog_taps[#wsglog_taps + 1] = sp:install_write_tap(lo, hi, "wsglog", f) end
local function tapr(cpu, lo, hi, f) local sp = m.devices[cpu].spaces["program"]; wsglog_taps[#wsglog_taps + 1] = sp:install_read_tap(lo, hi, "wsglog", f) end
wsglog_taps = {}        -- kept: a tap goes when it is collected
if game == "galaga" then
	for _, cpu in ipairs({":maincpu", ":sub", ":sub2"}) do
		tapw(cpu, 0x6800, 0x681f, function(a, d) log:write(string.format("W %d %d %d\n", now(), a - 0x6800, d)) end)
	end
elseif game == "mspacman" then
	tapw(":maincpu", 0x5040, 0x505f, function(a, d) log:write(string.format("W %d %d %d\n", now(), a - 0x5040, d)) end)
	tapw(":maincpu", 0x5001, 0x5001, function(a, d) log:write(string.format("E %d %d\n", now(), d & 1)) end)
elseif game == "mappy" then
	for cpu, base in pairs({[":maincpu"] = 0x4000, [":sub"] = 0x0000}) do
		tapw(cpu, base, base + 0x3f, function(a, d) log:write(string.format("W %d %d %d\n", now(), a - base, d)) end)
	end
	for cpu, base in pairs({[":maincpu"] = 0x5006, [":sub"] = 0x2006}) do
		tapw(cpu, base, base + 1, function(a, d) log:write(string.format("E %d %d\n", now(), a & 1)) end)
	end
elseif game == "rthunder" then
	for cpu, base in pairs({[":cpu1"] = 0x4000, [":mcu"] = 0x1000}) do
		tapw(cpu, base, base + 0xff, function(a, d) log:write(string.format("V %d %d %d\n", now(), a - base, d)) end)
		tapw(cpu, base + 0x100, base + 0x13f, function(a, d) log:write(string.format("W %d %d %d\n", now(), a - base - 0x100, d)) end)
		tapr(cpu, base + 0x100, base + 0x13f, function(a, d)
			if (a & 7) == 5 then log:write(string.format("R %d %d %d\n", now(), a - base - 0x100, d)) end
		end)
	end
end
local nsamp = 0
m.sounds[":namco"].hook = true
emu.register_sound_update(function(t)
	local d = t[":namco"]
	if not d then return end
	local c = d[1]
	local n = #c
	local i = 1
	while i <= n do
		local k = math.min(n - i + 1, 1000)
		slog:write(string.pack("<" .. string.rep("f", k), table.unpack(c, i, i + k - 1)))
		i = i + k
	end
	nsamp = nsamp + n
end)
-- a coin, a start, and the fire button now and then, so the game makes sounds
local fields = {}
for _, p in pairs(m.ioport.ports) do
	for fn, f in pairs(p.fields) do fields[fn] = f end
end
local coin, start, fire = fields["Coin 1"], fields["1 Player Start"] or fields["P1 Start"], fields["P1 Button 1"]
math.randomseed(1)
local frame = 0
local probe = os.getenv("WSG_PROBE") == "1"
local c0 = tonumber(os.getenv("WSG_COIN") or "300")   -- the frame the coin goes in
emu.register_frame_done(function()
	frame = frame + 1
	if coin then coin:set_value((frame >= c0 and frame < c0 + 6) and 1 or 0) end
	if start then start:set_value((frame >= c0 + 120 and frame < c0 + 126) and 1 or 0) end
	if fire then fire:set_value((frame > c0 + 400 and frame % 40 < 3) and 1 or 0) end
	-- WSG_PROBE=1: pokes from here while the game sounds, to try what MAME
	-- does with what the game itself does only in silence: the enable and
	-- the wave RAM (they act from the stream's last update), and register 5
	if probe and frame > c0 + 600 then
		local k = (frame - c0 - 600) % 97
		if game == "mappy" then
			local sp = m.devices[":maincpu"].spaces["program"]
			if k == 0 then sp:write_u8(0x5006, 0) elseif k == 3 then sp:write_u8(0x5007, 0) end
		elseif game == "mspacman" then
			local sp = m.devices[":maincpu"].spaces["program"]
			if k == 0 then sp:write_u8(0x5001, 0) elseif k == 3 then sp:write_u8(0x5001, 1) end
		elseif game == "rthunder" then
			local sp = m.devices[":cpu1"].spaces["program"]
			-- voice 7 made to sound, and 2 ms later (no update of mine between)
			-- the whole wave RAM rewritten
			if k == 0 or k == 50 then
				coroutine.resume(coroutine.create(function()
					sp:write_u8(0x4100 + 56, 15)
					sp:write_u8(0x4100 + 57, math.random(0, 15) << 4)
					sp:write_u8(0x4100 + 58, math.random(0x10, 0x60))
					emu.wait(0.002)
					for i = 0, 255 do sp:write_u8(0x4000 + i, math.random(0, 255)) end
				end))
			end
			if k == 40 then
				for i = 1, 8 do sp:read_u8(0x4105 + 8 * math.random(0, 7)) end
			end
		end
	end
end)
wsglog_stop = emu.add_machine_stop_notifier(function()
	log:close()
	slog:close()
	print(string.format("wsglog %s: %d samples, sample index %d at the end", game, nsamp, now()))
end)
