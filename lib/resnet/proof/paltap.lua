-- paltap.lua -- taitosj's palette in MAME (prove.sh palette): every
-- 30 frames, the palette RAM (0xd200 to 0xd27f, two bytes a pen) and
-- the 64 pens MAME's set_pens made from it, as one line:
--   P frame <128 bytes in hex> <64 pens as rrggbb>
-- and, the first time a pen isn't black, a coin and a start so the
-- game's own pictures (not only the attract mode's) are seen.
local frame = 0
local function line()
    local sp = manager.machine.devices[":maincpu"].spaces["program"]
    local pal = manager.machine.palettes[":palette"]
    local ram, pens = {}, {}
    for i = 0, 127 do ram[#ram + 1] = string.format("%02x", sp:read_u8(0xd200 + i)) end
    for i = 0, 63 do pens[#pens + 1] = string.format("%06x", pal:pen_color(i) & 0xffffff) end
    print(string.format("P %d %s %s", frame, table.concat(ram), table.concat(pens)))
end
local function field(port, name)
    local p = manager.machine.ioport.ports[port]
    return p and p.fields[name]
end
local coin, start = field(":IN2", "Coin 1"), field(":IN2", "1 Player Start")
emu.register_frame_done(function()
    frame = frame + 1
    if coin then coin:set_value((frame >= 600 and frame < 606) and 1 or 0) end
    if start then start:set_value((frame >= 660 and frame < 666) and 1 or 0) end
    if frame % 30 == 0 then line() end
end)
