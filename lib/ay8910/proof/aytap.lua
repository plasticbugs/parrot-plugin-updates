-- aytap.lua -- MAME 0.288's autoboot script for proof/compare.sh. It logs
-- each write to an AY's ports (and to anything else asked for, such as a
-- sound gate) with the machine time, which in a CPU's handler is that
-- CPU's local time, in the order MAME makes them, with the sound
-- manager's updates of every stream (tag U); and it saves each AY's
-- stream as MAME makes it, sample by sample (the sound hook).
--   AY_LOG       the log. A line: seconds attoseconds tag address data
--   AY_TAPS      what to log: "cpu:space:start:end:tag,..." (hex addresses),
--                for example ":audiocpu:program:4800:4fff:S"
--   AY_HOOK      a folder for the streams: NAME.CHANNEL.f32 (NAME the tag's
--                last part), floats, from sample 0
--   AY_DEVICES   the AYs' tags: ":ay1,:ay2"
--   AY_INPUTS    optional presses: "frame:port:field:frames,..." holds the
--                field of that input port from that frame for that many
--                frames
if not ay_tap_started then              -- (a soft reset runs the script again)
    ay_tap_started = true
    local out = assert(io.open(os.getenv("AY_LOG"), "w"))
    ay_taps = {}
    for spec in string.gmatch(os.getenv("AY_TAPS"), "[^,]+") do
        local cpu, sp, s, e, tag = string.match(spec, "^(.-):(%a+):(%x+):(%x+):(%w+)$")
        local space = manager.machine.devices[cpu].spaces[sp]
        local tap = space:install_write_tap(tonumber(s, 16), tonumber(e, 16), "ay" .. tag, function(offset, data, mask)
            local t = manager.machine.time
            out:write(string.format("%d %d %s %04x %02x\n", t.seconds, t.attoseconds, tag, offset, data))
            return nil
        end)
        table.insert(ay_taps, tap)
    end
    local files = {}
    for tag in string.gmatch(os.getenv("AY_DEVICES") or "", "[^,]+") do
        manager.machine.sounds[tag].hook = true
        files[tag] = {}
    end
    local dir = os.getenv("AY_HOOK")
    emu.register_sound_update(function(streams)
        -- (the sound manager has just brought every stream up to now: logged
        -- as tag U, for a write that comes after it from a CPU still behind)
        local t = manager.machine.time
        out:write(string.format("%d %d U 0000 00\n", t.seconds, t.attoseconds))
        for tag, chans in pairs(streams) do
            local f = files[tag]
            if f then
                for c, buf in ipairs(chans) do
                    if not f[c] then f[c] = assert(io.open(dir .. "/" .. string.match(tag, "([^:]+)$") .. "." .. (c - 1) .. ".f32", "wb")) end
                    local n = #buf
                    for i = 1, n, 2000 do
                        local j = math.min(i + 1999, n)
                        f[c]:write(string.pack("<" .. string.rep("f", j - i + 1), table.unpack(buf, i, j)))
                    end
                end
            end
        end
    end)
    local presses = {}
    for spec in string.gmatch(os.getenv("AY_INPUTS") or "", "[^,]+") do
        local fr, port, field, n = string.match(spec, "^(%d+):([^:]+):([^:]+):(%d+)$")
        if not fr then error("aytap.lua: what is " .. spec .. "?") end
        local p = manager.machine.ioport.ports[":" .. port]
        local fld = p and p.fields[field]
        if not fld then error("aytap.lua: no input " .. port .. " " .. field) end
        table.insert(presses, {tonumber(fr), fld, tonumber(n)})
    end
    local frame = 0
    ay_frame = emu.add_machine_frame_notifier(function()
        frame = frame + 1
        for _, p in ipairs(presses) do
            if frame == p[1] then p[2]:set_value(1) end
            if frame == p[1] + p[3] then p[2]:set_value(0) end
        end
    end)
    ay_stop = emu.add_machine_stop_notifier(function()
        out:close()
        for _, f in pairs(files) do for _, h in pairs(f) do h:close() end end
    end)
end
