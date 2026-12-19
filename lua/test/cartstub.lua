-- cartstub.lua: the cart's Lua functions, for a game's tests on a computer
-- (tools/lua32.sh runs them in the cart's Lua). It draws into a model of
-- the screen the way lua/api.c does, with the cart's font, and counts what
-- the console would mind. It plays no sound but keeps what was asked for,
-- and keeps the card's files in a table. It doesn't model speed, the
-- console's lists or how sprites look: lua/test/run.sh, sim/test.sh and
-- the cart do (the parrot-cart-lua skill, references/testing.md).
--
--   local cart = require("cartstub")
--   cart.start{home = "/My Game"}           -- a card with /My Game on it
--   cart.load("src/main.lua")               -- runs the file, then init()
--   cart.run(600, function(f)               -- 600 updates and pictures
--     return {right = true, fire = f % 30 == 0}
--   end)
--   assert(cart.clash.runs == 0, cart.clash.first)
--   cart.say(cart.note, cart.save_text("SCORES.SAV"))
--
-- cart.start's options (all can be left out):
--   home        the script's folder on the card ("/Lua"), where a name
--               without a folder goes
--   card        false: no card in the slot
--   home_made   false: the card doesn't have the home folder yet
--   features    the plugin's USB features, like {"PADS"} (default: all four)
--   clash       false: don't look for three colours in an 8-pixel run
--   text        "blocks": each letter counts as a solid 5x7 block (5x8 with a
--               tail), stricter than the font, for text that moves or changes
--   free        what mem() says is free (60000)
--   seed        math.random's seed, as the cart seeds it at each start: an
--               integer, or a list of two (default: tools/lua32.sh's
--               host_seed(), from LUA_SEED and LUA_SEED2, or the time)
--
-- cart.load(path) runs a script as the cart starts an app: the files
-- beside it stand in for the ones built into the plugin (require,
-- loadfile, dofile, file.read and file.size find them first). What the
-- file returns is cart.game (the cart ignores it), so a script that ends
-- with "return {state = state}" lets a test look inside.
--
-- An input is a table: up, down, left, right, fire, fire2 (true while
-- held), keypad ("0" to "9", "*", "#"), keys (a set of key() names held),
-- pad1, pad2 (pad() tables: buttons and lx, ly, rx, ry) and mouse (a
-- mouse() table). pressed = {key, char} and released = key call
-- keypressed and keyreleased, and midi = {status, a, b} calls midimessage.
--
-- After each picture: cart.clash.runs (8-pixel runs drawn with three
-- colours or more, counted in each picture that drew them), cart.clash.frames, cart.clash.first (where the first was),
-- cart.sprites_over (rows that had more than 4 sprites), cart.notes and
-- cart.note (menu_note's text), cart.sounds (sound calls), cart.voice[1..4]
-- (the last call for each voice), cart.frame (updates run).
--
-- print() is the cart's once cart.start has run: cart.say is the
-- computer's.
local cart = {}
cart.say = print

local W, H = 256, 192
local BLACK = 1
local NAMES = {"CLEAR", "BLACK", "GREEN", "LIGHT_GREEN", "DARK_BLUE", "BLUE", "DARK_RED", "CYAN", "RED",
               "LIGHT_RED", "DARK_YELLOW", "YELLOW", "DARK_GREEN", "MAGENTA", "GRAY", "WHITE"}
local BUTTONS = {up = true, down = true, left = true, right = true, fire = true, fire2 = true}
local FONT = host_font and host_font()  -- the cart's font (lua32), else each letter is drawn as a block

local px                -- the screen: px[y * W + x] = colour (1 to 15)
local pen               -- the colour used last, for calls that leave it out
local opt, held, was, keypad_held, keypad_was, input, text_y
local files, folders    -- the card: files[path] = bytes, folders[path] = true
local dir               -- the loaded script's folder on this computer
local loaded            -- require's modules
local sprites, shape_rows, zoomed
local touched           -- the 8-pixel runs drawn on since the last look

local function fail(fmt, ...) error(string.format(fmt, ...), 3) end

-- ---- arguments, as lua/api.c checks them --------------------------------------------------
local function num(v, what)
  local n = tonumber(v)
  if not n then fail("bad argument (%s expected, got %s)", what or "number", type(v)) end
  return n
end

local function geti(v)
  local n = num(v)
  if not (n > -4096) then return -4096 end
  if n > 4096 then return 4096 end
  return math.floor(n)
end

local function opti(v, default) if v == nil then return default end return geti(v) end

local function colour(c)
  if c == nil then return pen end
  c = math.floor(num(c))
  if c < 0 or c > 15 then fail("a colour is 0 to 15") end
  pen = c == 0 and BLACK or c
  return pen
end

local function nearest(v)
  if not (v > -4096) then return -4096 end
  if v > 4096 then return 4096 end
  return math.floor(v + 0.5)
end

-- ---- drawing, as lua/api.c draws -----------------------------------------------------------
local function put(x, y, c)
  if x >= 0 and x < W and y >= 0 and y < H then
    px[y * W + x] = c
    touched[(y * W + x) >> 3] = true
  end
end

local function fill(x, y, w, h, c)
  local x0, y0 = math.max(0, x), math.max(0, y)
  local x1, y1 = math.min(W, x + w), math.min(H, y + h)
  for yy = y0, y1 - 1 do
    local row = yy * W
    for xx = x0, x1 - 1 do px[row + xx] = c end
    for r = (row + x0) >> 3, (row + x1 - 1) >> 3 do touched[r] = true end
  end
end

local function segment(x0, y0, x1, y1, c)
  local dx, dy = math.abs(x1 - x0), -math.abs(y1 - y0)
  local sx, sy = x0 < x1 and 1 or -1, y0 < y1 and 1 or -1
  local err = dx + dy
  while true do
    put(x0, y0, c)
    if x0 == x1 and y0 == y1 then return end
    local e2 = 2 * err
    if e2 >= dy then err = err + dy; x0 = x0 + sx end
    if e2 <= dx then err = err + dx; y0 = y0 + sy end
  end
end

-- three colours or more in an 8-pixel run drawn on since the last look
local function clash_check()
  local runs, first = 0, nil
  for r in pairs(touched) do
    local at = r << 3
    local a, b, bad = px[at], nil, nil
    for i = 1, 7 do
      local k = px[at + i]
      if k ~= a and k ~= b then
        if not b then b = k else bad = k break end
      end
    end
    if bad then
      runs = runs + 1
      local x, y = at % W, at // W
      local here = string.format("x %d to %d, y %d (colours %d %d %d)", x, x + 7, y, a, b, bad)
      if not first or at < first[1] then first = {at, here} end
    end
  end
  touched = {}
  first = first and first[2]
  if runs > 0 then
    cart.clash.runs = cart.clash.runs + runs
    cart.clash.frames = cart.clash.frames + 1
    cart.clash.first = cart.clash.first or (first .. " after update " .. cart.frame)
  end
end

local function sprite_rows()
  local size = (shape_rows or 8) * (zoomed and 2 or 1)
  local count = {}
  for _, s in pairs(sprites) do
    for y = math.max(0, s.y), math.min(H - 1, s.y + size - 1) do count[y] = (count[y] or 0) + 1 end
  end
  for _, n in pairs(count) do
    if n > 4 then cart.sprites_over = cart.sprites_over + 1 end
  end
end

-- ---- the card, and the files built in -----------------------------------------------------
local function path_of(name)
  if type(name) ~= "string" then fail("a file name, please") end
  if name:sub(1, 1) == "/" then return name end
  return (opt.home == "/" and "" or opt.home) .. "/" .. name
end

local function folder_of(path) return path:match("^(.*)/[^/]*$") end

local function need_card(path)
  if not opt.card then fail("%s: there's no card in the slot", path) end
end

local function folder_there(path)
  local f = folder_of(path)
  return f == "" or folders[f]
end

-- a file built into the plugin: one beside the loaded script
local function builtin(name)
  if not dir or type(name) ~= "string" or name:sub(1, 1) == "/" or not host_read then return nil end
  return host_read(dir .. "/" .. name)
end

local function le32(n)
  return string.char(n & 255, (n >> 8) & 255, (n >> 16) & 255, (n >> 24) & 255)
end

local FILE = {}
function FILE.save(name, text, room)
  local path = path_of(name)
  if type(text) ~= "string" then fail("file.save: the save is a string") end
  room = opti(room, 4000)
  if room < 1 or room > 1048576 - 8 then fail("the room is 1 byte to 1 MB") end
  need_card(path)
  local old = files[path]
  if not old then
    if not folder_there(path) then fail("%s: no such folder", path) end
    old = "LSV1" .. le32(0) .. string.rep("\0", room)
    files[path] = old
  end
  if #text + 8 > #old then fail("%s: the save holds %d bytes, and this is %d", path, #old - 8, #text) end
  files[path] = "LSV1" .. le32(#text) .. text .. old:sub(9 + #text)
end
function FILE.load(name)
  local d = opt.card and files[path_of(name)]
  if not d or #d < 8 or d:sub(1, 4) ~= "LSV1" then return nil end
  local n = string.unpack("<I4", d, 5)
  if n + 8 > #d then return nil end
  return d:sub(9, 8 + n)
end
function FILE.read(name, offset, count)
  local d = builtin(name)
  if not d then
    local path = path_of(name)
    need_card(path)
    d = files[path] or fail("%s: no such file", path)
  end
  offset = opti(offset, 0)
  return d:sub(offset + 1, count and offset + geti(count) or nil)
end
function FILE.size(name)
  local d = builtin(name) or (opt.card and files[path_of(name)])
  return d and #d or nil
end
function FILE.list(folder)
  local path = path_of(folder or ""):gsub("/$", "")
  need_card(path)
  if path ~= "" and not folders[path] then fail("%s: no such folder", path) end
  local out = {}
  for p, d in pairs(files) do
    if folder_of(p) == path then out[#out + 1] = {name = p:match("[^/]*$"), size = #d, folder = false} end
  end
  for p in pairs(folders) do
    if folder_of(p) == path then out[#out + 1] = {name = p:match("[^/]*$"), size = 0, folder = true} end
  end
  table.sort(out, function(a, b) return a.name < b.name end)
  return out
end
function FILE.create(name, size)
  local path = path_of(name)
  size = geti(size)
  if size < 1 or size > 1048576 then fail("a new file is 1 byte to 1 MB") end
  need_card(path)
  if files[path] then return false end
  if not folder_there(path) then fail("%s: no such folder", path) end
  files[path] = string.rep("\0", size)
  return true
end
function FILE.write(name, offset, text)
  local path = path_of(name)
  need_card(path)
  local d = files[path] or fail("%s: no such file", path)
  offset = geti(offset)
  if offset + #text > #d then fail("%s: that's past the end of the file", path) end
  files[path] = d:sub(1, offset) .. text .. d:sub(offset + #text + 1)
end
function FILE.delete(name)
  local path = path_of(name)
  need_card(path)
  if folders[path] then fail("%s: that's a folder", path) end
  local there = files[path] ~= nil
  files[path] = nil
  return there
end
function FILE.mkdir(name)
  local path = path_of(name or ""):gsub("/$", "")
  need_card(path)
  local made, at = false, ""
  for part in path:gmatch("[^/]+") do
    at = at .. "/" .. part
    if files[at] then fail("%s: a file has that name", at) end
    made = not folders[at]
    folders[at] = true
  end
  return made
end

-- ---- the globals ---------------------------------------------------------------------------
local function off(feature)
  return function() fail("this plugin was built without %s", feature) end
end

local function has(feature)
  for _, f in ipairs(opt.features) do if f == feature then return true end end
  return false
end

local function voice(v)
  v = geti(v)
  if v < 1 or v > 3 then fail("a voice is 1, 2 or 3") end
  return v
end

local function volume(v)
  v = opti(v, 15)
  if v < 0 or v > 15 then fail("a volume is 0 to 15") end
  return v
end

local function pitch(p)
  if type(p) == "number" then return p end
  if type(p) ~= "string" or not (p:match("^[A-Ga-g][#b]?$") or p:match("^[A-Ga-g][#b]?%-?%d$")) then
    fail("a note is like C4, F#3 or Bb5")
  end
  return p
end

local function sound(v, ...)
  cart.sounds = cart.sounds + 1
  cart.voice[v] = {...}
end

local G = {}
function G.cls(c)
  text_y = 0
  fill(0, 0, W, H, c == nil and BLACK or colour(c))
end
function G.pset(x, y, c) x, y = geti(x), geti(y); put(x, y, colour(c)) end
function G.pget(x, y)
  x, y = geti(x), geti(y)
  return (x >= 0 and x < W and y >= 0 and y < H) and px[y * W + x] or 0
end
function G.line(x0, y0, x1, y1, c)
  x0, y0, x1, y1 = geti(x0), geti(y0), geti(x1), geti(y1)
  segment(x0, y0, x1, y1, colour(c))
end
function G.lines(points, x, y, c, angle, scale)
  if type(points) ~= "table" then fail("lines: a list of points, please") end
  x, y = x and num(x) or 0, y and num(y) or 0
  c = colour(c)
  angle, scale = angle and num(angle) or 0, scale and num(scale) or 1
  local ca, sa = angle ~= 0 and math.cos(angle) * scale or scale, angle ~= 0 and math.sin(angle) * scale or 0
  local n = #points
  local lx, ly, run = 0, 0, 0
  local i = 1
  while i <= n + 1 do
    local v = points[i]
    if i > n or type(v) ~= "number" then
      if i <= n and v ~= false then fail("lines: item %d of the list isn't a number or false", i) end
      if run == 1 then put(lx, ly, c) end
      run = 0
      i = i + 1
    else
      if i + 1 > n then fail("lines: the list ends with an x and no y") end
      local vy = points[i + 1]
      if type(vy) ~= "number" then fail("lines: item %d of the list isn't a number", i + 1) end
      local qx, qy = nearest(x + v * ca - vy * sa), nearest(y + v * sa + vy * ca)
      if run > 0 then segment(lx, ly, qx, qy, c) end
      lx, ly, run = qx, qy, run + 1
      i = i + 2
    end
  end
end
function G.rect(x, y, w, h, c)
  x, y, w, h = geti(x), geti(y), geti(w), geti(h)
  c = colour(c)
  if w <= 0 or h <= 0 then return end
  fill(x, y, w, 1, c); fill(x, y + h - 1, w, 1, c); fill(x, y, 1, h, c); fill(x + w - 1, y, 1, h, c)
end
function G.rectfill(x, y, w, h, c)
  x, y, w, h = geti(x), geti(y), geti(w), geti(h)
  fill(x, y, w, h, colour(c))
end
local function circle(cx, cy, r, c, filled)
  cx, cy, r = geti(cx), geti(cy), geti(r)
  c = colour(c)
  if r < 0 then return end
  if r > 512 then r = 512 end
  local x, y, err = r, 0, 1 - r
  while x >= y do
    if filled then
      fill(cx - x, cy + y, 2 * x + 1, 1, c); fill(cx - x, cy - y, 2 * x + 1, 1, c)
      fill(cx - y, cy + x, 2 * y + 1, 1, c); fill(cx - y, cy - x, 2 * y + 1, 1, c)
    else
      put(cx + x, cy + y, c); put(cx - x, cy + y, c); put(cx + x, cy - y, c); put(cx - x, cy - y, c)
      put(cx + y, cy + x, c); put(cx - y, cy + x, c); put(cx + y, cy - x, c); put(cx - y, cy - x, c)
    end
    y = y + 1
    if err < 0 then err = err + 2 * y + 1
    else x = x - 1; err = err + 2 * (y - x) + 1 end
  end
end
function G.circ(x, y, r, c) circle(x, y, r, c, false) end
function G.circfill(x, y, r, c) circle(x, y, r, c, true) end
function G.print(text, x, y, c, scale)
  text = tostring(text)
  local placed = x ~= nil
  x = placed and geti(x) or 0
  y = placed and geti(y) or text_y
  c = colour(c)
  scale = math.max(1, math.min(8, opti(scale, 1)))
  if not placed then
    text_y = text_y + 8 * scale
    cart.printed[#cart.printed + 1] = text
  end
  local w = 6 * scale
  local at = x
  for i = 1, #text do
    if at >= W then break end
    if at + w > 0 then
      local ch = text:byte(i)
      if ch < 32 or ch > 126 then ch = 63 end
      local g = opt.text ~= "blocks" and FONT and FONT[ch - 31]
      local tail = ch == 44 or ch == 103 or ch == 106 or ch == 112 or ch == 113 or ch == 121   -- , g j p q y
      for r = 0, 7 do
        local bits = g and g:byte(r + 1) or (ch ~= 32 and (r < 7 or tail) and 0xF8 or 0)
        for b = 0, 5 do
          if (bits >> (7 - b)) & 1 == 1 then
            if scale == 1 then put(at + b, y + r, c) else fill(at + b * scale, y + r * scale, scale, scale, c) end
          end
        end
      end
    end
    at = at + w
  end
  return x + #text * w
end
local IMAGE = {}
function G.image(rows)
  if type(rows) ~= "table" then fail("image: a list of rows, please") end
  local h = #rows
  if h < 1 or h > H then fail("an image has 1 to 192 rows") end
  local w = 0
  for r = 1, h do
    if type(rows[r]) ~= "string" then fail("each row of an image is a string") end
    w = math.max(w, #rows[r])
  end
  if w < 1 or w > W then fail("an image is 1 to 256 pixels wide") end
  local img = setmetatable({w = w, h = h, px = {}}, IMAGE)
  for r = 1, h do
    local s = rows[r]
    for i = 1, w do
      local ch = s:sub(i, i)
      local v = 0
      if ch:match("^[0-9a-fA-F]$") then v = tonumber(ch, 16)
      elseif ch ~= "." and ch ~= " " and ch ~= "" then
        fail("row %d of the image has '%s': use 0-9, a-f, and . for see-through", r, ch)
      end
      img.px[(r - 1) * w + i] = v
    end
  end
  return img
end
function G.blit(img, x, y, fx, fy, c)
  if getmetatable(img) ~= IMAGE then fail("blit: an image from image(), please") end
  x, y = geti(x), geti(y)
  local one = c ~= nil and colour(c) or nil
  for j = 0, img.h - 1 do
    local dy = y + j
    if dy >= 0 and dy < H then
      local row = (fy and img.h - 1 - j or j) * img.w
      for i = 0, img.w - 1 do
        local v = img.px[row + (fx and img.w - 1 - i or i) + 1]
        if v ~= 0 then put(x + i, dy, one or v) end
      end
    end
  end
end
function G.shape(n, rows)
  n = geti(n)
  if type(rows) ~= "table" or (#rows ~= 8 and #rows ~= 16) then fail("a shape is 8 rows of 8 or 16 rows of 16") end
  if n < 1 or n > (#rows == 16 and 64 or 256) then fail("that shape number is too big for its size") end
  shape_rows = #rows
end
function G.sprite(n, x, y, s, c)
  n = geti(n)
  if n < 1 or n > 32 then fail("a sprite is 1 to 32") end
  if x == nil then sprites[n] = nil return end
  x, y, s = geti(x), geti(y), geti(s)
  if s < 1 or s > 256 then fail("a shape is 1 to 256") end
  sprites[n] = {x = x, y = y, shape = s, colour = colour(c)}
end
function G.zoom(on) zoomed = on and true or false end
function G.tone(v, hz, vol, t) v = voice(v); sound(v, "tone", num(hz), volume(vol), opti(t, 0)) end
function G.note(v, p, vol, t) v = voice(v); sound(v, "note", pitch(p), volume(vol), opti(t, 0)) end
function G.noise(kind, vol, t)
  kind = geti(kind)
  if kind < 1 or kind > 8 then fail("a noise is 1 to 8") end
  sound(4, "noise", kind, volume(vol), opti(t, 0))
end
function G.volume(v, level)
  v = geti(v)
  if v < 1 or v > 4 then fail("a voice is 1 to 4 (4 is the noise)") end
  sound(v, "volume", volume(level))
end
function G.mute()
  cart.sounds = cart.sounds + 1
  for v = 1, 4 do cart.voice[v] = {"mute"} end
end
function G.btn(name)
  if not BUTTONS[name] then fail("%s isn't a button", tostring(name)) end
  return held[name] and true or false
end
function G.btnp(name)
  if not BUTTONS[name] then fail("%s isn't a button", tostring(name)) end
  return (held[name] and not was[name]) and true or false
end
function G.keypad() return keypad_held end
function G.keypadp() return keypad_held ~= keypad_was and keypad_held or nil end
function G.pad(n)
  if n ~= 1 and n ~= 2 then fail("a pad is 1 or 2") end
  return input["pad" .. n]
end
function G.key(name) return (input.keys and input.keys[name]) and true or false end
function G.mouse() return input.mouse end
function G.time() return cart.frame / 60 end
function G.frame() return cart.frame end
function G.fps() return 60 end
function G.mem() return math.floor(collectgarbage("count") * 1024), opt.free end
function G.menu_note(text)
  cart.note = tostring(text):sub(1, 32)
  cart.notes[#cart.notes + 1] = cart.note
end

-- require, loadfile and dofile: the loaded script's folder first
local host_require, host_loadfile = require, loadfile
local function script_path(name)
  if dir and name:sub(1, 1) ~= "/" then return dir .. "/" .. name end
  return name
end
function G.loadfile(name, ...)
  local f, err = host_loadfile(script_path(name), ...)
  if not f and dir then f, err = host_loadfile(name, ...) end
  return f, err
end
function G.dofile(name) return assert(G.loadfile(name))() end
function G.require(name)
  if loaded[name] ~= nil then return loaded[name] end
  local f = dir and host_loadfile(script_path(name:gsub("%.", "/") .. ".lua"))
  if not f then return host_require(name) end
  local r = f(name)
  if r == nil then r = true end
  loaded[name] = r
  return r
end

-- cart.start(options): a new cart, its functions in the globals
function cart.start(o)
  opt = o or {}
  opt.home = opt.home or "/Lua"
  opt.card = opt.card ~= false
  opt.features = opt.features or {"PADS", "KEYBOARD", "MOUSE", "MIDI_IN"}
  opt.free = opt.free or 60000
  if type(opt.seed) == "table" then math.randomseed(opt.seed[1], opt.seed[2])
  elseif opt.seed then math.randomseed(opt.seed)
  elseif host_seed then math.randomseed(host_seed()) end
  px = {}
  for i = 0, W * H - 1 do px[i] = BLACK end
  pen, text_y = 15, 0
  held, was, keypad_held, keypad_was, input = {}, {}, nil, nil, {}
  files, folders, dir, loaded = {}, {}, nil, {}
  if opt.home_made ~= false and opt.home ~= "/" then
    local at = ""
    for part in opt.home:gmatch("[^/]+") do at = at .. "/" .. part; folders[at] = true end
  end
  sprites, shape_rows, zoomed, touched = {}, nil, false, {}
  cart.frame, cart.notes, cart.note, cart.sounds, cart.voice, cart.printed = 0, {}, nil, 0, {}, {}
  cart.clash = {runs = 0, frames = 0}
  cart.sprites_over = 0
  cart.files, cart.folders = files, folders
  for k, f in pairs(G) do _G[k] = f end
  if not has("PADS") then _G.pad = off("PADS") end
  if not has("KEYBOARD") then _G.key = off("KEYBOARD") end
  if not has("MOUSE") then _G.mouse = off("MOUSE") end
  for i, name in ipairs(NAMES) do _G[name] = i - 1 end
  _G.WIDTH, _G.HEIGHT = W, H
  _G.file = {}
  for k, f in pairs(FILE) do _G.file[k] = f end
  _G.midi = {send = (has("MIDI_IN") or has("MIDI_OUT")) and function() return false end or off("MIDI_IN or MIDI_OUT")}
  _G.usb = {mode = function() return "host" end,
            status = function() return {pads = 0, keyboards = 0, mice = 0, midi = false} end}
  _G.init, _G.update, _G.draw = nil, nil, nil
  _G.keypressed, _G.keyreleased, _G.midimessage = nil, nil, nil
  _G.io, _G.os, _G.debug, _G.package = nil, nil, nil, nil
  return cart
end

-- cart.load(path): runs the script's file, then its init()
function cart.load(path)
  dir = path:match("^(.*)/[^/]*$") or "."
  local chunk = assert(host_loadfile(path))
  cart.game = chunk()
  if init then init() end
  return cart
end

-- cart.step(input): an update with that input, and a picture
function cart.step(i)
  input = i or {}
  was, keypad_was = held, keypad_held
  held = {}
  for k in pairs(BUTTONS) do held[k] = input[k] and true or false end
  keypad_held = input.keypad
  if input.pressed and keypressed then keypressed(input.pressed[1], input.pressed[2]) end
  if input.released and keyreleased then keyreleased(input.released) end
  if input.midi and midimessage then midimessage(table.unpack(input.midi)) end
  cart.frame = cart.frame + 1
  if update then update() end
  if draw then draw(cart.frame == 1) end
  if opt.clash ~= false then clash_check() end
  sprite_rows()
  return cart
end

-- cart.run(n, inputs): n steps, inputs(f) giving each one's input
function cart.run(n, inputs)
  for f = 1, n do cart.step(inputs and inputs(f) or {}) end
  return cart
end

-- the text of a save on the card, or nil
function cart.save_text(name) return FILE.load(name) end

-- a file put on the card before the run (its bytes as they are), and its folders
function cart.put(path, bytes)
  files[path] = bytes
  local at = ""
  for part in (folder_of(path) or ""):gmatch("[^/]+") do at = at .. "/" .. part; folders[at] = true end
end

-- the screen's colour at x, y (1 to 15)
function cart.pixel(x, y) return px[y * W + x] end

return cart
