-- tools/mame-compare/trace.lua: MAME's debugger traces and disassembly for
-- a compare (README.md "Traces"). dump.lua loads it when MC_TRACE names this
-- file, so a trace has dump.lua's frames, input script and dump; run it
-- through mame-trace.sh, which runs MAME headless with -debug -debugger none.
--
-- The environment:
--   MC_TRACE_CPUS   the CPUs to trace, apart by spaces: TAG, or
--                   TAG=REG:SIZE,REG:SIZE for the registers too (MAME's
--                   state names, SIZE 1, 2 or 4 bytes). One CPU at most
--                   with registers (below).
--   MC_TRACE_FROM   the frame whose end the traces start at (0: before the
--                   first instruction)
--   MC_TRACE_DASM   disassemblies, apart by spaces: TAG,FIRST,LAST
--   MC_TRACE_LOOPS  1 to let MAME fold loops ("loops for N instructions")
--
-- It writes, in the folder MAME runs in (the debugger takes file names
-- split at commas, so they are kept short and plain):
--   trace-TAG.txt              a line an instruction: the registers before
--                              it, then MAME's "PC: instruction" (the tag's
--                              colons as dashes: trace-maincpu.txt), and a
--                              line "-- frame N" where frame N ended
--   dasm-TAG-FIRST-LAST.txt    MAME's dasm of FIRST..LAST, at the trace's
--                              start (a banked area as it is mapped then)
--
-- What the debugger does here, on MAME 0.288:
-- - Commands run only from Lua (manager.machine.debugger:command). With
--   -debugger none a -debugscript is never read, as nothing stops the
--   debugger to read it.
-- - A trace's action ({tracelog ...}) writes to the trace of the CPU the
--   debugger shows, with that CPU's registers, whichever CPU runs it. So
--   one CPU a run gets registers: the one shown (debugger.visible_cpu, set
--   here). mame-trace.sh makes a run for each, and the runs are the same.
-- - dasm without its CPU argument reads the CPU shown, the main CPU, so the
--   CPU is always given: dasm FILE,FIRST,LENGTH,1,TAG. "focus TAG" doesn't
--   change which CPU is shown; it makes the debugger ignore every other
--   CPU, so their traces stop. It is never used here.
-- - The debugger starts stopped, and stopping shows the CPU it stopped on
--   (the main CPU): that would take the registers away from the CPU shown
--   until the first frame's end. trace.lua sets it running when it loads,
--   before the first instruction, and shows its CPU again at each frame.
-- - The debugger reads a number as hex, and a bare one can be a register's
--   name (A, BC, DE): numbers go to it as 0x... or #decimal.
local function fail(msg) error("trace.lua: " .. msg, 0) end
local function getenv(k) local v = os.getenv(k) if v == "" then v = nil end return v end
local machine = manager.machine
local dbg = machine.debugger or fail("no debugger: MAME needs -debug -debugger none (mame-trace.sh)")
local from = math.tointeger(tonumber(getenv("MC_TRACE_FROM") or "0")) or fail("MC_TRACE_FROM: a frame")
local loops = getenv("MC_TRACE_LOOPS") == "1"
dbg.execution_state = "run"             -- (no stop at the first instruction: above)

local function device(tag) return machine.devices[tag] or fail("no CPU " .. tag) end
local function file_of(tag) return (tag:gsub("^:", ""):gsub(":", "-")) end

local cpus, shown = {}, nil
for item in (getenv("MC_TRACE_CPUS") or ""):gmatch("%S+") do
  local tag, regs = item:match("^([^=]+)=?(.*)$")
  local c = { tag = tag, dev = device(tag), file = "trace-" .. file_of(tag) .. ".txt", regs = {} }
  for r in regs:gmatch("[^,]+") do
    local name, size = r:match("^([%w_]+):([124])$")
    if not name then fail(item .. ": a register is NAME:1, NAME:2 or NAME:4, not " .. r) end
    c.regs[#c.regs + 1] = { name = name, digits = 2 * tonumber(size) }
  end
  if #c.regs > 0 then
    if shown then fail("registers for " .. shown.tag .. " and " .. tag .. ": one CPU a run (the debugger writes them for the CPU it shows)") end
    shown = c
  end
  cpus[#cpus + 1] = c
end
local dasms = {}
for item in (getenv("MC_TRACE_DASM") or ""):gmatch("%S+") do
  local tag, first, last = item:match("^([^,]+),([^,]+),([^,]+)$")
  first, last = math.tointeger(tonumber(first or "")), math.tointeger(tonumber(last or ""))
  if not first or not last or last < first then fail("MC_TRACE_DASM: TAG,FIRST,LAST, not " .. item) end
  device(tag)
  dasms[#dasms + 1] = { tag = tag, first = first, last = last,
                        file = string.format("dasm-%s-%04X-%04X.txt", file_of(tag), first, last) }
end

local function command(c) dbg:command(c) end
-- a line in each CPU's trace: tracelog writes to the CPU shown
local function mark(n)
  for _, c in ipairs(cpus) do
    dbg.visible_cpu = c.dev
    command(string.format('tracelog "-- frame %%d\\n",#%d', n))
  end
  if shown then dbg.visible_cpu = shown.dev end
end

local started, stopped = false, false
local T = {}
function T.frame(n)
  if stopped or n < from then return end
  if not started then
    started = true
    for _, d in ipairs(dasms) do
      command(string.format("dasm %s,0x%X,0x%X,1,%s", d.file, d.first, d.last - d.first + 1, d.tag))
    end
    for _, c in ipairs(cpus) do
      local cmd = string.format("trace %s,%s,%s", c.file, c.tag, loops and "" or "noloop")
      if #c.regs > 0 then
        local fmt, args = {}, {}
        for _, r in ipairs(c.regs) do
          fmt[#fmt + 1] = string.format("%s=%%0%dX ", r.name, r.digits)
          args[#args + 1] = r.name
        end
        cmd = cmd .. string.format(',{tracelog "%s",%s}', table.concat(fmt), table.concat(args, ","))
      end
      command(cmd)
    end
    if shown then dbg.visible_cpu = shown.dev end
  end
  mark(n)
end
function T.stop()
  if stopped then return end
  stopped = true
  for _, c in ipairs(cpus) do command("trace off," .. c.tag) end
end
return T
