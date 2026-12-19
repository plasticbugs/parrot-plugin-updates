-- files.lua: the card. Opened from the menu, it reads, lists, makes,
-- writes and deletes files in its folder, makes folders, and counts its
-- runs in a save.
-- test/run.sh runs it three times on a card image and checks the files.

local ok, err = pcall(function()
  local lib = require "lib"                     -- lib.lua, beside this script
  assert(lib.answer == 42, "require")
  assert(file.read("notes.txt") == "one\ntwo\nthree\n", "read")
  assert(file.read("notes.txt", 4, 3) == "two", "read part")
  assert(file.read("/Lua/notes.txt", 8) == "three\n", "read by its whole path")
  assert(file.size("notes.txt") == 14, "size")
  assert(file.size("nothere.txt") == nil, "size of nothing")
  assert(not pcall(file.read, "nothere.txt"), "read of nothing")

  local names = {}
  for _, e in ipairs(file.list()) do names[#names + 1] = e.name .. (e.folder and "/" or "") .. ":" .. e.size end
  table.sort(names)
  local listing = table.concat(names, " ")
  assert(listing:find("lib.lua:", 1, true) and listing:find("notes.txt:14", 1, true) and listing:find("SUB/:", 1, true), "list: " .. listing)
  assert(#file.list("/") >= 1, "list the card's top folder")
  assert(file.read("SUB/deep.txt") == "deep\n", "a folder inside")
  assert(not pcall(file.list, "NOFOLDER"), "list of nothing")

  -- a file of a fixed size, written in place
  local made = file.create("DATA.BIN", 1000)
  assert(file.size("DATA.BIN") == 1000, "create")
  if made then assert(file.read("DATA.BIN") == string.rep("\0", 1000), "a new file is zeros") end
  file.write("DATA.BIN", 510, "ACROSS")         -- over the end of its first 512 bytes
  assert(file.read("DATA.BIN", 508, 10) == "\0\0ACROSS\0\0", "write")
  assert(not pcall(file.write, "DATA.BIN", 998, "TOO LONG"), "a write past the end")
  assert(file.create("DATA.BIN", 1000) == false, "create again")

  -- OLD.TXT was on the card: deleted on the first run, and not there after
  local first = file.load("RUNS.SAV") == nil
  assert(file.delete("OLD.TXT") == first, "delete of a file that was on the card")
  assert(file.size("OLD.TXT") == nil, "OLD.TXT is gone")

  -- a file made, then deleted: gone from the card, and a second delete finds nothing
  assert(file.create("GONE.BIN", 2000) == true, "create before a delete")
  assert(file.delete("GONE.BIN") == true, "delete")
  assert(file.size("GONE.BIN") == nil, "a deleted file has no size")
  assert(file.delete("GONE.BIN") == false, "delete of nothing")
  assert(file.delete("NOFOLDER/x.txt") == false, "delete in a folder that isn't there")
  assert(not pcall(file.delete, "SUB"), "a folder isn't deleted")
  assert(file.read("SUB/deep.txt") == "deep\n", "the folder is still there")

  -- folders: made once, with the folders above them; a file in the way is an error
  assert(file.mkdir("NEWDIR") == first, "mkdir")
  assert(file.mkdir("NEWDIR") == false, "mkdir of a folder that's there")
  assert(#file.list("NEWDIR") == 0, "a new folder is empty")
  assert(file.mkdir("NEST/ONE/TWO") == first, "mkdir with the folders above it")
  file.save("NEST/ONE/TWO/DEEP.SAV", "deep")
  assert(file.load("NEST/ONE/TWO/DEEP.SAV") == "deep", "a save in a new folder")
  assert(not pcall(file.mkdir, "notes.txt"), "mkdir where a file is")
  assert(file.mkdir() == false, "mkdir of the script's folder, which is there")

  -- a save: a string, kept between runs
  local runs = (tonumber(file.load("RUNS.SAV")) or 0) + 1
  file.save("RUNS.SAV", tostring(runs))
  assert(file.load("RUNS.SAV") == tostring(runs), "save")
  assert(file.load("nothere.sav") == nil, "load of nothing")
  assert(not pcall(file.save, "SMALL.SAV", string.rep("x", 200), 100), "a save too big for its room")
  file.save("SMALL.SAV", string.rep("y", 100), 100)
  assert(file.load("SMALL.SAV") == string.rep("y", 100), "a save that just fits")
  -- up to 504 bytes a save is one sector, written once; past that, two writes
  local long = string.rep("b", 600) .. runs
  file.save("SIZES.SAV", string.rep("a", 504))
  assert(file.load("SIZES.SAV") == string.rep("a", 504), "a save of one sector")
  file.save("SIZES.SAV", long)
  assert(file.load("SIZES.SAV") == long, "a save longer than a sector")
  file.save("SIZES.SAV", "short")
  assert(file.load("SIZES.SAV") == "short", "a short save after a long one")
  file.save("SIZES.SAV", long)
  menu_note("files run " .. runs)
end)
if not ok then menu_note(tostring(err):sub(1, 32)) print(err) end

function draw() cls() print(ok and "FILES FINE" or "FILES WRONG", 8, 8, WHITE) end
