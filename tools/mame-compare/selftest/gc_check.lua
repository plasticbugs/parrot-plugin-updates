-- gc_check.lua -- for selftest.sh: a tap and a frame notifier kept in
-- globals, and a tap and a notifier whose objects are dropped. In MAME the
-- dropped ones stop when the collector takes them; fake_mame.lua (FAKE_MODE
-- gc) collects every frame, so they stop at once.
local space = manager.machine.devices[":maincpu"].spaces.program
_G.kept_tap, _G.kept_frame, _G.dropped_tap, _G.dropped_frame = 0, 0, 0, 0
_G.keep = {
  space:install_write_tap(0xc000, 0xc03f, "kept", function() _G.kept_tap = _G.kept_tap + 1 end),
  emu.add_machine_frame_notifier(function() _G.kept_frame = _G.kept_frame + 1 end),
}
do
  local t = space:install_write_tap(0xc000, 0xc03f, "dropped", function() _G.dropped_tap = _G.dropped_tap + 1 end)
  local s = emu.add_machine_frame_notifier(function() _G.dropped_frame = _G.dropped_frame + 1 end)
end
