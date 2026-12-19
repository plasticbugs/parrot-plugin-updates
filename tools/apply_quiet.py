#!/usr/bin/env python3
"""apply_quiet.py SDK_DIR [--dry-run] [--kernel screen|frames|both] | apply_quiet.py --check FILE...

The quiet layout: everything a kernel reads in its own 8K, $8000-$9FFF, so
the console's cartridge select stays /8000. A Z80 loop at $8xxx that reads
data in another 8K switches the select on nearly every read, and without
the Super Game Module that gave full-screen glitches and stray lines.

The frame kernel: each frame's list at $9000-$9FFF instead of $C000. Core 1
serves $8000-$8FFF from the kernel's bank and $9000-$9FFF from the list's,
picked by A12 (cvfserve.S's LOOKUP: one immediate, the same cycles). The
frame start's selects at $FF80+ keep their place (once a frame). Castle and
Galaga built this way played clean (2026-11-29).

The screen kernel (midihello.asm, cvkernel.c, PSG Synth's own loop): the
mailbox at $8F00 instead of $FF00, the reports at $8F80 instead of $FF80, the
list at $9000-$9FFF (4K) instead of $A000-$FEFF. Its old layout switched the
select to /E000 on every sound poll and to /A000 on every list byte. The
kernel's code is the same but for its operands; core 1's loop is the same,
with its report window from REPORT_BASE (A7-A11 high, A12-A14 low). A list
is 4K at most (CVS_LIST_MAX), so a whole screen goes as several.

SDK_DIR is a copy of the cart's SDK: a plugin's sdk/, the kit's sdk/, or the
cart repository's root. Patched there, for the frame kernel:
  gbcv/kernel/gbkernel.asm              LIST EQU 0x9000, and an ASSERT
  firmware/revc/sdk/cvfserve.S          LOOKUP's bank bit A12 (sbfx #11)
  firmware/revc/sdk/cvframes.c          the C loops' bank bit, publish at $1000
  firmware/revc/sdk/cvframes.h          CVF_LIST_AT 0x9000, CVF_LIST_MAX 4K
  firmware/revc/sdk/test/cvframes_sim.py  the list where the kernel reads it
  gbcv/kernel/mamecart.lua              (the cart repository's) the list where
                                        the kernel reads it
for the screen kernel:
  firmware/revc/midihello/midihello.asm the mailbox's EQUs, and an ASSERT
  firmware/revc/midihello/mailbox.h     MB_BASE, LIST_BASE/SIZE, REPORT_*
  firmware/revc/midihello/pad.h         PAD_REPORT_BASE
  firmware/revc/sdk/cvkernel.c/.h       the report window, cvk_list's limit
  firmware/revc/sdk/cvscreen.c/.h       CVS_LIST_MAX 4K, cvs_update's limit
  firmware/revc/sdk/test/cvkernel_sim.py  the quiet bus shapes
and, when SDK_DIR's parent has them, the MAME scripts that play the cart:
  tools/mame/replay.lua (both kernels), tools/mame/controllers.lua,
  tools/mame/heal.lua, test/heal.lua, test/leave/leave.lua
and a plugin's own copy of the screen kernel's cart side (outside sdk/; in
the cart repository, midihello/ and padtest/): core 1's report window in a
.c file, SCREEN_LIST_MAX 8192 in a .h file.

By default it patches the kernel(s) the plugin's CMakeLists.txt builds with
(both for the kit's sdk/, the cart repository, or a CMakeLists.txt that names
neither); --kernel picks.

It is idempotent: a file already quiet is left alone. Each file must be one
of the known before-states; if any isn't (a plugin that changed its sdk/),
nothing is written and it says which file and which part it didn't find.
Other Lua scripts under the plugin that tap $C000, C code that reads the bus
pins and picks out A14 (Vectrex's start watch), and files that name the
screen kernel's old addresses are listed to look at. A frame plugin with a
Z80 kernel of its own (outside sdk/) that still reads a list at $C000 is
refused: the quiet loop serves $C000 from the kernel's bank.

--check FILE...: does a built .elf or .CVP have the quiet kernels? The frame
kernel by its list address and LOOKUP; the screen kernel read back from its
permuted image (hw3/pins.py's order). Prints a line for each kernel found;
exits 0 if all are quiet, 1 if any is old or mixed, 2 if a file has
neither kernel.

Python 3.8 or newer, standard library only."""
import argparse
import os
import re
import sys

# ---- the edits ------------------------------------------------------------------------
# Each edit: (what, [(old, new), ...], required). The first alternative whose
# old text is in the file exactly once is used. A required edit with none
# found refuses the file. 'all' as required: every occurrence, at least one.

KERNEL_NOTE = (
    ";\n"
    "; The list is in the kernel's own 8K ($8000-$9FFF): the cart serves $9000-\n"
    "; $9FFF from the list's bank (A12 picks it), so through a frame A13-A15\n"
    "; stay as they are and the console's /8000 select stays the one active,\n"
    "; but for the frame start's selects at $FF80+. A list is 4K at most (a\n"
    "; frame's time holds about 2,600 bytes).\n")

KERNEL = [
    ("the header's list address",
     [("; reports the controller to the cart, takes that frame's command list at\n; $C000, and runs it.\n",
       "; reports the controller to the cart, takes that frame's command list at\n; $9000, and runs it.\n"
       + KERNEL_NOTE)], True),
    ("the seq select's comment",
     [(";                       by putting the next list at $C000 (an empty one if",
       ";                       by putting the next list at $9000 (an empty one if")], False),
    ("the list format's heading", [("; A list, at $C000:", "; A list, at $9000:")], False),
    ("LIST", [("LIST            EQU     0xC000",
               "LIST            EQU     0x9000          ; (cvframes.h: CVF_LIST_AT)")], True),
    ("the frame start's comment",
     [("; the cart puts this frame's list at $C000", "; the cart puts this frame's list at $9000")], False),
    ("the kernel's end",
     [('                SAVEBIN "gbkernel.bin",0x8000,0x4000',
       '                ASSERT  $ <= LIST                ; (the kernel below its list)\n'
       '                SAVEBIN "gbkernel.bin",0x8000,0x4000')], True),
]

SERVE = [
    ("the A12 check",
     [('#if GPIO_A14 != 8\n#error "cvfserve.S: A14 on GPIO 8 (the bank; perm.h\'s MEGA_INDEX)"\n#endif\n',
       '#if GPIO_A14 != 8\n#error "cvfserve.S: A14 on GPIO 8 (perm.h\'s MEGA_INDEX)"\n#endif\n'
       '#if GPIO_A12 != 11\n#error "cvfserve.S: A12 on GPIO 11 (the bank: the list at $9000-$9FFF)"\n#endif\n')],
     True),
    ("LOOKUP's comment",
     [("// (r7 is the list's bank less the kernel's: A14, GPIO 8, picks.)",
       "// (r7 is the list's bank less the kernel's: A12, GPIO 11, picks: the list\n"
       "// at $9000-$9FFF, in the kernel's 8K, gbkernel.asm's LIST. The selects at\n"
       "// $FF80+ have A12 too: their bytes are the list bank's, as they were.)")], False),
    ("LOOKUP's bank bit",
     [("        sbfx    r2, r0, #8, #1              // A14: all ones, or 0",
       "        sbfx    r2, r0, #11, #1             // A12: all ones, or 0")], True),
]

FRAMES_C = [
    ("the list's place",
     [("#define BANK 0x4000\n",
       "#define BANK 0x4000\n"
       "// the list is at CVF_LIST_AT ($9000-$9FFF), in the kernel's 8K: A12 picks its bank\n"
       "#define LIST_BIT BIT(12)\n#define LIST_OFF ((uint32_t)CVF_LIST_AT - 0x8000u)\n"
       "_Static_assert(CVF_LIST_AT == 0x9000 && CVF_LIST_MAX == 0x1000, \"cvfserve.S's bank bit is A12\");\n")],
     True),
    ("the C loops' bank bit", [("in & A14_BIT ? cur : fixed", "in & LIST_BIT ? cur : fixed")], "all"),
    ("cvf_publish's limit",
     [("    if (f_ready || n > BANK) return false;", "    if (f_ready || n > CVF_LIST_MAX) return false;")], True),
    ("cvf_publish's copy",
     [("    for (size_t i = 0; i < n; i++) buf[bindex((uint32_t)i)] = perm_lut[list[i]];",
       "    for (size_t i = 0; i < n; i++) buf[bindex(LIST_OFF + (uint32_t)i)] = perm_lut[list[i]];")], True),
]

FRAMES_H = [
    ("core 1's map",
     [("//           $C000-$FFFF the list for this frame. Each frame the kernel reads",
       "//           $9000-$9FFF (A12 high) the list for this frame, in the kernel's\n"
       "//           own 8K, so the address's top lines and the console's /8000\n"
       "//           select stay as they are through a frame. Each frame the kernel reads")], True),
    ("the seq select", [("published the one at $C000.", "published the one at $9000.")], True),
    ("CVF_LIST_MAX",
     [("// been taken yet. n <= CVF_LIST_MAX.\n#define CVF_LIST_MAX 0x4000",
       "// been taken yet. n <= CVF_LIST_MAX: the list's 4K at $9000 (a frame's time\n"
       "// holds about 2,600 bytes of one).\n#define CVF_LIST_AT  0x9000\n#define CVF_LIST_MAX 0x1000")], True),
]

SIM = [
    ("the Kernel's list address",
     [("        self.frame = -1                    # the list at $C000\n",
       "        self.frame = -1                    # the list at LIST_AT\n"
       "        # where the kernel takes its list (LD HL,LIST after the seq select): $9000, the\n"
       "        # kernel's 8K (A12 picks the list's bank), or $C000 in older kernels (A14)\n"
       "        j = bytes(image[:0x400]).find(bytes([0xf6, 0xf0, 0x6f, 0x7e, 0x21]))\n"
       "        self.list_at = image[j + 5] | image[j + 6] << 8 if j >= 0 else 0xc000\n"
       "        self.list_end = 0xff80 if self.list_at == 0xc000 else self.list_at + 0x1000\n")], True),
    ("peek",
     [("    def peek(self, a):\n        if a >= 0xc000:\n            if a >= 0xff80: return 0\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - 0xc000] if a - 0xc000 < len(l) else 0\n",
       "    def in_list(self, a): return self.list_at <= a < self.list_end\n\n"
       "    def peek(self, a):\n        if a >= 0xff80: return 0\n        if self.in_list(a):\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - self.list_at] if a - self.list_at < len(l) else 0\n"),
      ("    def peek(self, a):\n        if a >= 0xc000:\n            if a >= 0xffc0: return 0\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - 0xc000] if a - 0xc000 < len(l) else 0\n",
       "    def in_list(self, a): return self.list_at <= a < self.list_end or (self.list_at == 0xc000 and a >= 0xc000)\n\n"
       "    def peek(self, a):\n        if a >= 0xffc0: return 0\n        if self.in_list(a):\n"
       "            l = self.lists[self.frame] if 0 <= self.frame < len(self.lists) else b'\\0\\0'\n"
       "            return l[a - self.list_at] if a - self.list_at < len(l) else 0\n")], True),
    ("the expected bytes",
     [("(a >= 0xc000 and self.frame >= len(self.lists))", "(self.in_list(a) and self.frame >= len(self.lists))")],
     True),
    ("the published list",
     [("                for i, b in enumerate(lists[f]): lmem[which * BANK + mega_index(i)] = b",
       "                lo = (k.list_at - 0x8000) & 0x3fff        # the list's place in its bank ($1000 at $9000, 0 at $C000)\n"
       "                for i, b in enumerate(lists[f]): lmem[which * BANK + mega_index(lo + i)] = b")], True),
]

LUA_DETECT = '''-- where the frame kernel takes its list: LD HL,LIST after the frame start's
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
'''
PROG1 = 'local prog = manager.machine.devices[":maincpu"].spaces["program"]\n'
PROG2 = 'local prog, iosp = cpu.spaces["program"], cpu.spaces["io"]\n'

REPLAY = [
    ("the finder", [(PROG1, PROG1 + LUA_DETECT)], True),
    ("the cart's tap",
     [('  replay_tap = prog:install_read_tap(0xC000, 0xFFFF, "cart", function(offset, d, mask)\n',
       '  local LIST_AT\n  local function cart(offset, d, mask)\n')], True),
    ("the list's bytes",
     [('    return bytes:byte(offset - 0xC000 + 1) or 0\n  end)\nelse\n',
       '    return bytes:byte(offset - LIST_AT + 1) or 0\n  end\n  replay_tap, LIST_AT = install_cart("cart", cart)\nelse\n')],
     True),
    ("the header", [("--   the frame kernel ('F' records)   a list at $C000, a new one for each",
                     "--   the frame kernel ('F' records)   a list at $9000 ($C000 in older kernels), a new one for each")],
     False),
]
CONTROLLERS = [
    ("the finder", [(PROG1, PROG1 + LUA_DETECT)], True),
    ("the cart's tap",
     [('controllers_tap = prog:install_read_tap(0xC000, 0xFFFF, "cart", function(offset, d, mask)\n',
       'local LIST_AT\nlocal function cart(offset, d, mask)\n')], True),
    ("the list's bytes",
     [('  return EMPTY:byte(offset - 0xC000 + 1) or 0\nend)\n',
       '  return EMPTY:byte(offset - LIST_AT + 1) or 0\nend\ncontrollers_tap, LIST_AT = install_cart("cart", cart)\n')],
     True),
]
HEAL = [
    ("the finder", [(PROG2, PROG2 + LUA_DETECT)], True),
    ("the cart's tap",
     [('heal_cart = prog:install_read_tap(0xC000, 0xFFFF, "heal_cart", function(offset, d, mask)\n',
       'local LIST_AT\nlocal function heal_read(offset, d, mask)\n')], True),
    ("the list's bytes",
     [('  return bytes:byte(offset - 0xC000 + 1) or 0\nend)\n',
       '  return bytes:byte(offset - LIST_AT + 1) or 0\nend\nheal_cart, LIST_AT = install_cart("heal_cart", heal_read)\n')],
     True),
    ("the header", [("list at $C000 for each read of $FFF0 | seq)",
                     "list at $9000, $C000 in older kernels, for each read of $FFF0 | seq)")], False),
]

MAMECART = [
    ("the finder", [(PROG1, PROG1 + LUA_DETECT)], True),
    ("the cart's tap",
     [('tap = prog:install_read_tap(0xC000, 0xFFFF, "gbcart", function(offset, d, mask)\n',
       'local LIST_AT\nlocal function gbcart(offset, d, mask)\n')], True),
    ("the list's index", [("  local i = offset - 0xC000 + 1\n", "  local i = offset - LIST_AT + 1\n")], True),
    ("the list's bytes",
     [("  return cur:byte(i) or 0\nend)\n",
       '  return cur:byte(i) or 0\nend\ntap, LIST_AT = install_cart("gbcart", gbcart)\n')], True),
    ("the header",
     [("-- cart image at $8000; this script answers reads of $C000-$FFFF the way the\n"
       "-- cart's core 1 would: the four report reads at the start of each frame,\n"
       "-- and the list at $C000, a new one for each $FFF0+seq read, each run once.\n",
       "-- cart image at $8000; this script answers the reads the cart's core 1\n"
       "-- would: the four report reads at the start of each frame, and the list\n"
       "-- where the kernel reads it ($9000, or $C000 in older kernels), a new one\n"
       "-- for each $FFF0+seq read, each run once.\n")], False),
]

# (path, edits, done marker, texts that mustn't be left, required file)
SDK_FILES = [
    ("gbcv/kernel/gbkernel.asm", KERNEL, "LIST            EQU     0x9000", [r"(?i)c000"], True),
    ("firmware/revc/sdk/cvfserve.S", SERVE, "sbfx    r2, r0, #11, #1", [r"sbfx\s+r2, r0, #8, #1", r"\$C000"], True),
    ("firmware/revc/sdk/cvframes.c", FRAMES_C, "#define LIST_BIT BIT(12)",
     [r"A14_BIT \? cur", r"bindex\(\(uint32_t\)i\)\]", r"\$C000"], True),
    ("firmware/revc/sdk/cvframes.h", FRAMES_H, "#define CVF_LIST_AT  0x9000", [r"\$C000", r"CVF_LIST_MAX 0x4000"], True),
    ("firmware/revc/sdk/test/cvframes_sim.py", SIM, "self.list_at",
     [r"if a >= 0xc000:", r"mega_index\(i\)\]"], False),
    ("gbcv/kernel/mamecart.lua", MAMECART, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"],
     False),
]
LUA_FILES = [
    ("tools/mame/replay.lua", REPLAY, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
    ("tools/mame/controllers.lua", CONTROLLERS, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
    ("tools/mame/heal.lua", HEAL, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
    ("test/heal.lua", HEAL, "install_cart(", [r'install_read_tap\(0xC000, 0xFFFF, "', r"offset - 0xC000"]),
]


# ---- the screen kernel's edits ---------------------------------------------------------
# The quiet screen kernel: everything midihello.asm reads is in its own 8K.
# The mailbox moves from $FF00 to $8F00, the reports from $FF80 to $8F80, the
# list from $A000-$FEFF to $9000-$9FFF (4K), and core 1's report window
# follows REPORT_BASE (A7-A11 high, A12-A14 low). CVS_LIST_MAX is 4K, so a
# whole screen goes as several lists. The kernel's code is the same but for
# its operands.

MH_NOTE_OLD = (";     the LIST_SEQ it found at start, which it never runs: the cart may have\n"
               ";     written that list for a screen this start doesn't have).\n;\n")
MH_NOTE_NEW = MH_NOTE_OLD + (
    "; Everything it reads is in its own 8K, $8000-$9FFF: the code, then the\n"
    "; mailbox at $8F00, the reports at $8F80 and the list at $9000-$9FFF (4K).\n"
    "; So the console's cartridge select stays /8000 all the time. With the\n"
    "; mailbox at $FF00 and the lists at $A000 up, every poll and every list byte\n"
    "; switched it to /E000 or /A000 and back, and without the Super Game Module\n"
    "; that switching gives stray lines and screen glitches (as the frame\n"
    "; kernel's lists at $C000 did). A whole screen is about 12.6K: the cart\n"
    "; sends it as several lists (cvscreen.h).\n;\n")

MH_EQU_OLD = (
    "SND_SEQ         EQU     0xFF00\n"
    "SND             EQU     0xFF01\n"
    "SND_LEN         EQU     10\n"
    "NSEQ            EQU     0xFF0B\n"
    "NCTL            EQU     0xFF0C\n"
    "LIST_SEQ        EQU     0xFF10\n"
    "LIST_FULL       EQU     0xFF11          ; nonzero: that list is a whole screen\n"
    "LIST            EQU     0xA000\n"
    "REPORT_ACK      EQU     0xFF80          ; | LIST_DONE & 31\n"
    "REPORT_HELLO    EQU     0xFFA0          ; | LIST_DONE & 31\n"
    "JOY_REPORT      EQU     0xFFC0          ; | lines | fire << 4\n"
    "KEY_REPORT      EQU     0xFFE0\n")
MH_EQU_NEW = (
    "SND_SEQ         EQU     0x8F00          ; the mailbox, $8F00-$8F7F (mailbox.h)\n"
    "SND             EQU     0x8F01\n"
    "SND_LEN         EQU     10\n"
    "NSEQ            EQU     0x8F0B\n"
    "NCTL            EQU     0x8F0C\n"
    "LIST_SEQ        EQU     0x8F10\n"
    "LIST_FULL       EQU     0x8F11          ; nonzero: that list is a whole screen\n"
    "LIST            EQU     0x9000          ; to $9FFF\n"
    "REPORT_ACK      EQU     0x8F80          ; | LIST_DONE & 31\n"
    "REPORT_HELLO    EQU     0x8FA0          ; | LIST_DONE & 31\n"
    "JOY_REPORT      EQU     0x8FC0          ; | lines | fire << 4\n"
    "KEY_REPORT      EQU     0x8FE0\n")

MH_ASM = [
    ("the header's note", [(MH_NOTE_OLD, MH_NOTE_NEW)], False),
    ("the mailbox's EQUs", [(MH_EQU_OLD, MH_EQU_NEW)], True),
    ("the kernel's end",
     [('                ASSERT  $ <= LIST\n                SAVEBIN "mhkernel.bin",0x8000,0x8000',
       '                ASSERT  $ <= SND_SEQ             ; (the kernel below its mailbox)\n'
       '                SAVEBIN "mhkernel.bin",0x8000,0x8000')], True),
]

MB_COMMENT_OLD = (
    "// The cart writes, the Z80 reads (it is ROM to the console):\n"
    "//   $A000-$FEFF  LIST      a VDP write list (vdp.h), when LIST_SEQ changes\n"
    "//   $FF00        SND_SEQ   changes whenever SND, NSEQ or NCTL does\n"
    "//   $FF01-$FF0A  SND       10 PSG bytes: tone low, tone high, volume for\n"
    "//                          channels 0-2, then the noise volume\n"
    "//   $FF0B        NSEQ      changes when NCTL is to be written (that restarts\n"
    "//                          the noise)\n"
    "//   $FF0C        NCTL      the noise control byte\n"
    "//   $FF10        LIST_SEQ  a new list is ready\n"
    "//   $FF11        LIST_FULL nonzero: it is a whole screen (as against VRAM\n"
    "//                          that vdp_init() describes), not changes\n"
    "//\n"
    "// The Z80 tells the cart things by reading $FF80-$FFFF, once a frame; the\n"
    "// address is the message, and the cart's bus loop notes it:\n"
    "//   $FF80 | seq   ACK      the last list it ran (LIST_SEQ & 31)\n"
    "//   $FFA0 | seq   HELLO    it has started and run no list yet: VRAM is as\n"
    "//                          vdp_init() says, and the screen must be sent whole.\n"
    "//                          seq is the last list it took as done unrun: the\n"
    "//                          LIST_SEQ it found at start, or a list of changes\n"
    "//   $FFC0 | ...   the joystick, and $FFE0 | ... the keypad (pad.h)\n")
MB_COMMENT_NEW = (
    "// Everything the kernel reads is in its own 8K, $8000-$9FFF, so the\n"
    "// console's cartridge select stays /8000 (the quiet layout): the kernel's\n"
    "// code from $8000, the mailbox at $8F00, the reports at $8F80, the list at\n"
    "// $9000. (Before, the mailbox was at $FF00 and the lists at $A000 up, and\n"
    "// each poll and list byte switched the select to /E000 or /A000 and back,\n"
    "// which without the Super Game Module gives stray lines and glitches.)\n"
    "//\n"
    "// The cart writes, the Z80 reads (it is ROM to the console):\n"
    "//   $8F00        SND_SEQ   changes whenever SND, NSEQ or NCTL does\n"
    "//   $8F01-$8F0A  SND       10 PSG bytes: tone low, tone high, volume for\n"
    "//                          channels 0-2, then the noise volume\n"
    "//   $8F0B        NSEQ      changes when NCTL is to be written (that restarts\n"
    "//                          the noise)\n"
    "//   $8F0C        NCTL      the noise control byte\n"
    "//   $8F10        LIST_SEQ  a new list is ready\n"
    "//   $8F11        LIST_FULL nonzero: it is a whole screen (as against VRAM\n"
    "//                          that vdp_init() describes), not changes\n"
    "//   $9000-$9FFF  LIST      a VDP write list (vdp.h), when LIST_SEQ changes:\n"
    "//                          4K at most, so a whole screen (about 12.6K) goes\n"
    "//                          as several lists (cvscreen.h)\n"
    "//\n"
    "// The Z80 tells the cart things by reading $8F80-$8FFF, once a frame; the\n"
    "// address is the message, and the cart's bus loop notes it:\n"
    "//   $8F80 | seq   ACK      the last list it ran (LIST_SEQ & 31)\n"
    "//   $8FA0 | seq   HELLO    it has started and run no list yet: VRAM is as\n"
    "//                          vdp_init() says, and the screen must be sent whole.\n"
    "//                          seq is the last list it took as done unrun: the\n"
    "//                          LIST_SEQ it found at start, or a list of changes\n"
    "//   $8FC0 | ...   the joystick, and $8FE0 | ... the keypad (pad.h)\n")

MAILBOX_H = [
    ("the map's comment", [(MB_COMMENT_OLD, MB_COMMENT_NEW)], False),
    ("MB_BASE", [("#define MB_BASE      0xFF00\n", "#define MB_BASE      0x8F00\n")], True),
    ("the list and the reports",
     [("#define MB_SIZE      0x80       // $FF00-$FF7F\n\n"
       "#define LIST_BASE    0xA000\n"
       "#define LIST_SIZE    0x5F00     // to $FEFF\n\n"
       "#define REPORT_ACK   0xFF80\n"
       "#define REPORT_HELLO 0xFFA0\n"
       "#define REPORT_BASE  0xFF80     // the cart's bus loop watches $FF80-$FFFF:\n",
       "#define MB_SIZE      0x80       // $8F00-$8F7F\n\n"
       "#define LIST_BASE    0x9000\n"
       "#define LIST_SIZE    0x1000     // to $9FFF\n\n"
       "#define REPORT_ACK   0x8F80\n"
       "#define REPORT_HELLO 0x8FA0\n"
       "#define REPORT_BASE  0x8F80     // the cart's bus loop watches $8F80-$8FFF:\n")], True),
]

PAD_H = [
    ("the reports' comment",
     [("//   $FFC0 | lines | fire << 4    joystick: lines N E S W, the left fire button\n"
       "//   $FFE0 | lines | fire << 4    keypad: the 4 code lines, the right fire button\n",
       "//   $8FC0 | lines | fire << 4    joystick: lines N E S W, the left fire button\n"
       "//   $8FE0 | lines | fire << 4    keypad: the 4 code lines, the right fire button\n")], False),
    ("PAD_REPORT_BASE",
     [("#define PAD_REPORT_BASE  0xFFC0     // A5 = 0 joystick, 1 keypad",
       "#define PAD_REPORT_BASE  0x8FC0     // A5 = 0 joystick, 1 keypad")], True),
]

# core 1's report window: the same lines in cvkernel.c and in the plugins'
# own copies of the loop (PSG Synth's midihello.c, the cart's Pad Test)
WINDOW_OLD = ("    win_val = 0;\n"
              "    for (uint l = 7; l < 15; l++) win_val |= 1u << line_gpio[l];\n"
              "    win_mask = win_val | NCART_BIT;\n")
WINDOW_NEW = ("    // the reports' window, REPORT_BASE-$8FFF (A7-A14 as REPORT_BASE has\n"
              "    // them: A7-A11 high, A12-A14 low), with nCART low\n"
              "    win_val = 0;\n"
              "    win_mask = NCART_BIT;\n"
              "    for (uint l = 7; l < 15; l++) {\n"
              "        win_mask |= 1u << line_gpio[l];\n"
              "        if ((REPORT_BASE - 0x8000u) >> l & 1) win_val |= 1u << line_gpio[l];\n"
              "    }\n")
WINDOW_MARK = "(REPORT_BASE - 0x8000u) >> l & 1"
WINDOW_LEFT = r"for \(uint l = 7; l < 15; l\+\+\) win_val \|= 1u << line_gpio\[l\];"

CVKERNEL_C = [
    ("the layout's checks",
     [('#include "../midihello/mailbox.h"\n',
       '#include "../midihello/mailbox.h"\n'
       '#include "cvscreen.h"                       // (and vdp.h: LIST_END)\n\n'
       "// the quiet layout: all the kernel reads in its own 8K ($8000-$9FFF), the\n"
       "// reports a window of 128 that core 1 tells by A7-A14\n"
       "_Static_assert(MB_BASE >= 0x8000 && MB_BASE + MB_SIZE == REPORT_BASE && (REPORT_BASE & 0x7F) == 0 &&\n"
       '               REPORT_BASE + 0x80 <= 0xA000 && LIST_BASE + LIST_SIZE <= 0xA000, "mailbox.h: the kernel\'s 8K");\n'
       '_Static_assert(CVS_LIST_MAX <= LIST_SIZE, "cvscreen.h: a list fits LIST");\n')], True),
    ("the reports' window", [(WINDOW_OLD, WINDOW_NEW)], True),
    ("cvk_list's limit",
     [("void cvk_list(const uint8_t *list, size_t n, bool full, uint8_t seq) {\n"
       "    for (size_t i = 0; i < n; i++) rom_ram[findex(LIST_BASE - 0x8000 + i)] = perm_lut[list[i]];\n",
       "void cvk_list(const uint8_t *list, size_t n, bool full, uint8_t seq) {\n"
       "    static const uint8_t none[1] = {LIST_END};\n"
       "    if (n > LIST_SIZE) {                    // it can't fit (cvs_update() makes none): the seq goes, nothing drawn\n"
       "        list = none;\n"
       "        n = 1;\n"
       "    }\n"
       "    for (size_t i = 0; i < n; i++) rom_ram[findex(LIST_BASE - 0x8000 + i)] = perm_lut[list[i]];\n")], True),
]

CVKERNEL_H = [
    ("the mailbox's comment", [("// the mailbox ($FF00-$FF7F, mailbox.h): set bytes, then publish what",
                                "// the mailbox ($8F00-$8F7F, mailbox.h): set bytes, then publish what")], False),
    ("cvk_list's comment",
     [("// a VDP write list at LIST_BASE, then its LIST_FULL and LIST_SEQ (published)\n",
       "// a VDP write list at LIST_BASE, then its LIST_FULL and LIST_SEQ (published).\n"
       "// n <= LIST_SIZE (4K, as cvs_update() makes them): a longer one isn't sent,\n"
       "// and the kernel gets an empty list with its seq\n")], False),
]

LIST_MAX_OLD = "#define CVS_LIST_MAX   8192         // a list's bytes: ~70 ms on the Z80\n"
LIST_MAX_NEW = ("#define CVS_LIST_MAX   4096         // a list's bytes, mailbox.h's LIST_SIZE: ~50 ms on the Z80\n"
                "                                    // (a whole screen, about 12.6K, goes as several)\n")
CVSCREEN_H = [("CVS_LIST_MAX", [(LIST_MAX_OLD, LIST_MAX_NEW)], True)]
CVSCREEN_C = [
    ("cvs_update's limit",
     [("size_t cvs_update(cvs_t *s, cvs_draw_fn draw, void *ctx, uint8_t *list, size_t max, uint32_t now_us) {\n"
       "    if (!s->ready || s->out) return 0;\n",
       "size_t cvs_update(cvs_t *s, cvs_draw_fn draw, void *ctx, uint8_t *list, size_t max, uint32_t now_us) {\n"
       "    if (!s->ready || s->out) return 0;\n"
       "    if (max > CVS_LIST_MAX) max = CVS_LIST_MAX;     // the kernel's list is 4K: a bigger buffer doesn't change that\n")],
     True),
]

KSIM = [
    ("the usage", [("            [--mhz N] [--model M] [--quiet]\n", "            [--mhz N] [--model M] [--quiet] [--old]\n")], True),
    ("the header",
     [("to the refresh address), the mailbox ($FF00-$FF1F) and the list ($A000 on)\n"
       "read as data, the reports (two reads of $FF80-$FFFF each), I/O, RAM; and at\n"
       "the end a RESET (the BIOS reading the header, $8000 and $8001).\n",
       "to the refresh address), the mailbox ($8F00-$8F1F) and the list ($9000-$9FFF)\n"
       "read as data, the reports (two reads of $8F80-$8FFF each), I/O, RAM; and at\n"
       "the end a RESET (the BIOS reading the header, $8000 and $8001). That is the\n"
       "quiet layout, all in the kernel's 8K; --old has the mailbox at $FF00, the\n"
       "reports at $FF80 and the lists at $A000 up, as kernels before it did.\n")], True),
    ("the layout",
     [('def program(bus, rng, ops):\n    """the kernel\'s bus cycles; returns the report reads as (index into\n'
       '    bus.checks, cart address), and when the RESET\'s header read starts"""\n',
       "# the kernel's map (mailbox.h): the mailbox, its reports, the list, and the list's size\n"
       "QUIET = (0x8f00, 0x8f80, 0x9000, 0x1000)\nOLD = (0xff00, 0xff80, 0xa000, 0x2000)\nLAYOUT = QUIET\n\n\n"
       'def program(bus, rng, ops):\n    """the kernel\'s bus cycles; returns the report reads as (index into\n'
       '    bus.checks, cart address), and when the RESET\'s header read starts"""\n'
       "    mb, rep, lst, lsize = LAYOUT\n")], True),
    ("the mailbox's reads",
     [("bus.cycle('rd', 0xff00 + rng.randrange(0x20))", "bus.cycle('rd', mb + rng.randrange(0x20))")], True),
    ("the list's reads",
     [("bus.cycle('rd', 0xa000 + rng.randrange(0x2000))", "bus.cycle('rd', lst + rng.randrange(lsize))")], True),
    ("the reports",
     [("        elif k < 0.68:                     # a report: ld a,(hl) twice at $FF80-$FFFF, then ret\n"
       "            a = 0xff80 + rng.randrange(0x80)\n",
       "        elif k < 0.68:                     # a report: ld a,(hl) twice at the reports' 128, then ret\n"
       "            a = rep + rng.randrange(0x80)\n")], True),
    ("the window",
     [("    win_val = sum(1 << lg[l] for l in range(7, 15))\n"
       "    for name, v in (('win_mask', win_val | NCART), ('win_val', win_val), ('a5_gpio', lg[5]), ('a6_gpio', lg[6])):\n",
       "    rep = LAYOUT[1] - 0x8000               # (mailbox_setup(): A7-A14 as REPORT_BASE has them, nCART low)\n"
       "    win_val = sum(1 << lg[l] for l in range(7, 15) if rep >> l & 1)\n"
       "    win_mask = sum(1 << lg[l] for l in range(7, 15)) | NCART\n"
       "    for name, v in (('win_mask', win_mask), ('win_val', win_val), ('a5_gpio', lg[5]), ('a6_gpio', lg[6])):\n")],
     True),
    ("--old",
     [("    ap.add_argument('--quiet', action='store_true')\n    a = ap.parse_args()\n    cs.set_mhz(a.mhz)\n",
       "    ap.add_argument('--quiet', action='store_true')\n"
       "    ap.add_argument('--old', action='store_true', help=\"the old layout: the mailbox at $FF00, the lists at $A000 up\")\n"
       "    a = ap.parse_args()\n    cs.set_mhz(a.mhz)\n    if a.old: LAYOUT = OLD\n")], True),
    ("the summary",
     [("    print('cvkernel.c at %g MHz, %s bus%s: wrong bytes %d, false RESETs %d; smallest margin: opcode %.0f ns, data %.0f ns'\n"
       "          % (a.mhz, a.model, ', disturbed pins' if a.bounce else '', nbad, resets, w['m1'], w['rd']))\n",
       "    print('cvkernel.c at %g MHz, %s bus%s, %s layout: wrong bytes %d, false RESETs %d; smallest margin: opcode %.0f ns, data %.0f ns'\n"
       "          % (a.mhz, a.model, ', disturbed pins' if a.bounce else '', 'old' if a.old else 'quiet', nbad, resets, w['m1'], w['rd']))\n")],
     False),
]

SCREEN_LUA_DETECT = '''  -- the screen kernel's map: its mailbox (SND_SEQ is its first byte), from
  -- the sound routine's LD A,(SND_SEQ) / LD HL,$7002 / CP (HL) / RET Z, and
  -- its list, from run_list's LD HL,LIST / PUSH HL / CALL. The reports are
  -- the 128 bytes after the mailbox. $8F00 and $9000 now (the quiet layout,
  -- all in the kernel's 8K), $FF00 and $A000 in older kernels.
  local MB, LIST
  for a = 0x8000, 0x8400 do
    local function b(i) return prog:read_u8(a + i) end
    if not MB and b(0) == 0x3A and b(3) == 0x21 and b(4) == 0x02 and b(5) == 0x70 and b(6) == 0xBE and b(7) == 0xC8 then
      MB = b(1) | b(2) << 8
    end
    if not LIST and b(0) == 0x21 and b(3) == 0xE5 and b(4) == 0xCD then LIST = b(1) | b(2) << 8 end
  end
  MB, LIST = MB or 0xFF00, LIST or 0xA000
  local REP = MB + 0x80
  local LIST_END = LIST < MB and MB or LIST + 0x1000      -- (older kernels: the list ran up to the mailbox)
'''
REPLAY_SCREEN = [
    ("the header",
     [("--   the screen kernel ('K' records)  a VDP write list at $A000 and the\n"
       "--     mailbox at $FF00; the next list once the kernel reports the last one\n"
       "--     run (ACK, or HELLO before its first: a read of $FF80 / $FFA0 | seq).\n",
       "--   the screen kernel ('K' records)  a VDP write list at $9000 and the\n"
       "--     mailbox at $8F00, all in the kernel's own 8K ($A000 and $FF00 in\n"
       "--     older kernels: this script reads which from the kernel's code);\n"
       "--     the next list once the kernel reports the last one run (ACK, or\n"
       "--     HELLO before its first: a read of $8F80 / $8FA0 | seq).\n"),
      ("--   the screen kernel ('K' records)  a VDP write list at $A000 and the\n"
       "--     mailbox at $FF00; the next list once the kernel reports the last one\n"
       "--     run (ACK, or HELLO before its first: a read of $FF80 / $FFA0 | seq)\n",
       "--   the screen kernel ('K' records)  a VDP write list at $9000 and the\n"
       "--     mailbox at $8F00, all in the kernel's own 8K ($A000 and $FF00 in\n"
       "--     older kernels: this script reads which from the kernel's code);\n"
       "--     the next list once the kernel reports the last one run (ACK, or\n"
       "--     HELLO before its first: a read of $8F80 / $8FA0 | seq)\n")], False),
    ("the screen kernel's map",
     [("else\n  -- the mailbox: silence (the PSG's own latch bytes), no list yet\n",
       "else\n" + SCREEN_LUA_DETECT + "  -- the mailbox: silence (the PSG's own latch bytes), no list yet\n")], True),
    ("sound.bin's comment",
     [("  -- cvk_start() (little end first), and the mailbox's $FF00-$FF0C as\n",
       "  -- cvk_start() (little end first), and the mailbox's first 13 bytes as\n")], False),
    ("the cart's function",
     [('  replay_tap = prog:install_read_tap(0xA000, 0xFFFF, "cart", function(offset, d, mask)\n'
       "    if offset >= 0xFF80 then\n",
       "  local function cart(offset, d, mask)\n    if offset >= REP and offset < REP + 0x80 then\n")], True),
    ("the mailbox and the list",
     [("    elseif offset >= 0xFF00 then\n"
       "      if offset == 0xFF00 and #snd > 0 then sound_step() end   -- (the kernel reads SND_SEQ all the time)\n"
       "      return mb[offset - 0xFF00]\n"
       "    end\n"
       "    return cur and cur.bytes:byte(offset - 0xA000 + 1) or 0xFF\n"
       "  end)\n"
       "end",
       "    elseif offset >= MB and offset < MB + 0x80 then\n"
       "      if offset == MB and #snd > 0 then sound_step() end   -- (the kernel reads SND_SEQ all the time)\n"
       "      return mb[offset - MB]\n"
       "    elseif offset >= LIST and offset < LIST_END then\n"
       "      return cur and cur.bytes:byte(offset - LIST + 1) or 0xFF\n"
       "    end\n"
       "    return d\n"
       "  end\n"
       "  if LIST < MB then\n"
       '    replay_tap = prog:install_read_tap(LIST, 0xFFFF, "cart", cart)\n'
       "  else\n"
       '    replay_tap = { prog:install_read_tap(MB, REP + 0x7F, "cart", cart), prog:install_read_tap(LIST, LIST_END - 1, "cart_list", cart) }\n'
       "  end\n"
       '  print(string.format("replay: the screen kernel\'s mailbox at $%04X, its list at $%04X", MB, LIST))\n'
       "end"),
      ("    elseif offset >= 0xFF00 then\n"
       "      return mb[offset - 0xFF00]\n"
       "    end\n"
       "    return cur and cur.bytes:byte(offset - 0xA000 + 1) or 0xFF\n"
       "  end)\n"
       "end",
       "    elseif offset >= MB and offset < MB + 0x80 then\n"
       "      return mb[offset - MB]\n"
       "    elseif offset >= LIST and offset < LIST_END then\n"
       "      return cur and cur.bytes:byte(offset - LIST + 1) or 0xFF\n"
       "    end\n"
       "    return d\n"
       "  end\n"
       "  if LIST < MB then\n"
       '    replay_tap = prog:install_read_tap(LIST, 0xFFFF, "cart", cart)\n'
       "  else\n"
       '    replay_tap = { prog:install_read_tap(MB, REP + 0x7F, "cart", cart), prog:install_read_tap(LIST, LIST_END - 1, "cart_list", cart) }\n'
       "  end\n"
       '  print(string.format("replay: the screen kernel\'s mailbox at $%04X, its list at $%04X", MB, LIST))\n'
       "end")], True),
]
LEAVE = [
    ("the HELLO's address",
     [("local TITLE, NMI, PARKED = 0x8024, 0x8021, 64\n",
       "local TITLE, NMI, PARKED = 0x8024, 0x8021, 64\n"
       "-- the kernel's HELLO reports: its mailbox + $A0 (the sound routine's\n"
       "-- LD A,(SND_SEQ) / LD HL,$7002 / CP (HL) / RET Z has the mailbox): $8FA0\n"
       "-- now, $FFA0 in older kernels\n"
       'local mb = kernel:find("\\x21\\x02\\x70\\xBE\\xC8", 1, true)\n'
       "mb = mb and mb > 3 and kernel:byte(mb - 2) | kernel:byte(mb - 1) << 8 or 0xFF00\n"
       "local HELLO = mb + 0xA0\n")], True),
    ("the HELLO's test",
     [("  if s.until_hello and offset >= 0xFFA0 and offset < 0xFFC0 then",
       "  if s.until_hello and offset >= HELLO and offset < HELLO + 0x20 then")], True),
]

# A plugin's own copy of core 1's loop and screen code (PSG Synth's
# src/midihello.c and screen.h; in the cart's repository midihello/ and
# padtest/): the report window, and its list size
OWN_C = [
    ("the reports' window", [(WINDOW_OLD, WINDOW_NEW)], True),
    ("the header's report addresses",
     [("//           notes the kernel's reports (mailbox.h): reads of $FF80-$FFFF\n",
       "//           notes the kernel's reports (mailbox.h): reads of $8F80-$8FFF\n")], False),
    ("the header's mailbox",
     [("//           in a mailbox at $FF00 inside that image, which the kernel\n",
       "//           in a mailbox at $8F00 inside that image, which the kernel\n")], False),
    ("the header's lists",
     [("//           screen drawn here and sent as VDP write lists at $A000\n",
       "//           screen drawn here and sent as VDP write lists at $9000\n")], False),
    ("the reports' comment",
     [("// Reports: a read in $FF80-$FFFF (A7-A14 high, nCART low) counts once the\n",
       "// Reports: a read in $8F80-$8FFF (A7-A11 high, A12-A14 low) counts once the\n"),
      ("// As midihello.c: a read in $FF80-$FFFF (A7-A14 high, nCART low) counts once\n"
       "// the pins have held still for 3 samples; it goes in report[kind] (kind =\n",
       "// As midihello.c: a read in $8F80-$8FFF (A7-A11 high, A12-A14 low) counts\n"
       "// once the pins have held still for 3 samples; it goes in report[kind] (kind =\n")], False),
]
OWN_H = [
    ("SCREEN_LIST_MAX",
     [("#define SCREEN_LIST_MAX   8192          // a list's bytes: ~70 ms on the Z80\n",
       "#define SCREEN_LIST_MAX   4096          // a list's bytes, mailbox.h's LIST_SIZE: ~50 ms on the Z80\n")], True),
]

# (path in the SDK, edits, done marker, texts that mustn't be left, required file)
SCREEN_SDK_FILES = [
    ("firmware/revc/midihello/midihello.asm", MH_ASM, "SND_SEQ         EQU     0x8F00",
     [r"EQU\s+0x(FF[0-9A-Fa-f]{2}|A000)\b"], True),
    ("firmware/revc/midihello/mailbox.h", MAILBOX_H, "#define MB_BASE      0x8F00",
     [r"0xFF00|0xFF80|0xFFA0|0xA000|0x5F00"], True),
    ("firmware/revc/midihello/pad.h", PAD_H, "#define PAD_REPORT_BASE  0x8FC0", [r"0xFFC0"], True),
    ("firmware/revc/sdk/cvkernel.c", CVKERNEL_C, WINDOW_MARK, [WINDOW_LEFT], True),
    ("firmware/revc/sdk/cvkernel.h", CVKERNEL_H, "($8F00-$8F7F, mailbox.h)", [r"\$FF00-\$FF7F"], True),
    ("firmware/revc/sdk/cvscreen.h", CVSCREEN_H, "#define CVS_LIST_MAX   4096", [r"CVS_LIST_MAX\s+8192"], True),
    ("firmware/revc/sdk/cvscreen.c", CVSCREEN_C, "if (max > CVS_LIST_MAX) max = CVS_LIST_MAX;", [], True),
    ("firmware/revc/sdk/test/cvkernel_sim.py", KSIM, "QUIET = (0x8f00", [r"0xff00 \+ rng", r"0xa000 \+ rng"], False),
]
SCREEN_LUA_FILES = [
    ("tools/mame/replay.lua", REPLAY_SCREEN, "local REP = MB + 0x80", [r'install_read_tap\(0xA000, 0xFFFF', r"offset - 0xA000"]),
    ("test/leave/leave.lua", LEAVE, "local HELLO = mb + 0xA0", [r"offset >= 0xFFA0"]),
]


class Refused(Exception):
    pass


def patch_text(rel, s, edits, marker, leftovers):
    """(new text, 'patched'|'quiet'); raises Refused"""
    if marker in s:
        bad = [p for p in leftovers if re.search(p, s)]
        if bad:
            raise Refused(f"{rel}: half quiet (it has {marker.strip()!r} but still {bad[0]!r}); fix it by hand")
        return s, "quiet"
    for what, alts, required in edits:
        if required == "all":
            hits = [(o, n) for o, n in alts if o in s]
            if not hits:
                raise Refused(f"{rel}: {what} not found ({alts[0][0].strip()[:60]!r})")
            for o, n in hits:
                s = s.replace(o, n)
            continue
        for o, n in alts:
            c = s.count(o)
            if c == 1:
                s = s.replace(o, n)
                break
            if c > 1:
                raise Refused(f"{rel}: {what} is there {c} times, expected once ({o.strip()[:60]!r})")
        else:
            if required:
                raise Refused(f"{rel}: {what} not found ({alts[0][0].strip()[:60]!r}): not a copy this script knows")
    left = [p for p in leftovers if re.search(p, s)]
    if left:
        line = next(l for l in s.splitlines() if re.search(left[0], l))
        raise Refused(f"{rel}: still has the old addresses after the patch ({line.strip()[:70]!r}): not a copy "
                      "this script knows")
    return s, "patched"


def own_kernels(root, sdk):
    """a frame plugin's own Z80 kernels (outside sdk/) that still take a list at $C000"""
    cm = os.path.join(root, "CMakeLists.txt")
    try:
        text = re.sub(r"#[^\n]*", "", open(cm, encoding="utf-8", errors="replace").read())
    except OSError:
        return []
    if not re.search(r"\b(cvframes_use|parrotcart_frames)\s*\(", text):
        return []
    found = []
    for d, dirs, files in os.walk(root):
        dirs[:] = [x for x in dirs if not x.startswith((".", "build")) and os.path.join(d, x) != sdk]
        for n in files:
            if n.lower().endswith((".asm", ".z80", ".s80")):
                p = os.path.join(d, n)
                t = open(p, encoding="utf-8", errors="replace").read()
                code = "\n".join(l.split(";")[0] for l in t.splitlines())
                # a ColecoVision cart image (ORG $8000) that names $C000: not the code of a
                # system the plugin emulates (the MSX plugin's C-BIOS)
                if re.search(r"(?im)^\s*ORG\s+(0x8000|\$8000|8000h)\b", code) and \
                        re.search(r"(?i)\b0xC000\b|\$C000\b|\bC000h\b", code):
                    found.append(os.path.relpath(p, root))
    return found


# wording only, applied wherever the old text is still there (also to a
# copy that is otherwise quiet already)
WORDING = {
    "firmware/revc/sdk/test/cvframes_sim.py": [
        ("its opcode fetches and operands from the fixed bank, its list's bytes from\n"
         "$C000 on, the four selects of a frame's start, the NMI through the BIOS's\n",
         "its opcode fetches and operands from the fixed bank, its list's bytes from\n"
         "$9000 on ($C000 in older kernels), the four selects of a frame's start, the\n"
         "NMI through the BIOS's\n")],
}


def uses_kernels(root):
    """the kernels a plugin's CMakeLists.txt builds with: {'screen', 'frames'}, empty if it names neither"""
    try:
        text = re.sub(r"#[^\n]*", "", open(os.path.join(root, "CMakeLists.txt"), encoding="utf-8", errors="replace").read())
    except (OSError, TypeError):
        return set()
    k = set()
    if re.search(r"\b(parrotcart_screen|cvkernel_use|parrotcart_lua)\s*\(|midihello\.asm", text):
        k.add("screen")
    if re.search(r"\b(parrotcart_frames|cvframes_use)\s*\(", text):
        k.add("frames")
    return k


def patch_files(base, files, report, texts, kind):
    """patch SDK files (rel, edits, marker, leftovers, required) under base into texts; raises Refused"""
    for rel, edits, marker, leftovers, needed in files:
        p = os.path.join(base, rel)
        if not os.path.exists(p):
            if needed:
                why = "an SDK copy from before the two-sample loop?" if kind == "frames" else "not an SDK copy?"
                raise Refused(f"{rel}: missing ({why}): update sdk/ first")
            report.append(f"  skip     {rel} (not in this copy)")
            continue
        old = texts[p][1] if p in texts else open(p, encoding="utf-8").read()
        new, state = patch_text(rel, old, edits, marker, leftovers)
        for o, better in WORDING.get(rel, []):
            if o in new:
                new = new.replace(o, better)
                state = "patched"
        texts[p] = (texts[p][0] if p in texts else old, new)
        report.append(f"  {state:8} {rel}")


def own_screen_copies(scan, skip, report, texts):
    """a plugin's own copies of the screen kernel's cart side: core 1's report window
    (PSG Synth's midihello.c, the cart's Pad Test) and its list size (SCREEN_LIST_MAX)"""
    for d, dirs, files in os.walk(scan):
        dirs[:] = sorted(x for x in dirs if not x.startswith((".", "build")) and os.path.join(d, x) not in skip)
        for n in sorted(files):
            p = os.path.normpath(os.path.join(d, n))
            if p in skip or not n.endswith((".c", ".h")):
                continue
            try:
                t = open(p, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            rel = os.path.relpath(p, scan)
            if n.endswith(".c") and (WINDOW_OLD in t or WINDOW_MARK in t) and "win_val" in t:
                new, state = patch_text(rel, t, OWN_C, WINDOW_MARK, [WINDOW_LEFT])
            elif n.endswith(".h") and re.search(r"#define\s+SCREEN_LIST_MAX\s", t):
                if not re.search(r"#define\s+SCREEN_LIST_MAX\s+8192\b", t):
                    m = re.search(r"#define\s+SCREEN_LIST_MAX\s+(\d+)", t)
                    if m and int(m.group(1)) <= 4096:
                        report.append(f"  quiet    {rel} (its own list size, {m.group(1)})")
                        continue
                    raise Refused(f"{rel}: SCREEN_LIST_MAX isn't 8192 or 4096 or less: set it to LIST_SIZE (4096) by hand")
                new, state = patch_text(rel, t, OWN_H, "#define SCREEN_LIST_MAX   4096", [r"SCREEN_LIST_MAX\s+8192"])
            else:
                continue
            texts[p] = (t, new)
            report.append(f"  {state:8} {rel} (the plugin's own copy)")


def screen_notes(scan, skip, known):
    """files to look at: the screen kernel's old addresses outside what this script patches"""
    notes = []
    for d, dirs, files in os.walk(scan):
        dirs[:] = sorted(x for x in dirs if not x.startswith((".", "build")) and os.path.join(d, x) not in skip)
        for n in sorted(files):
            p = os.path.normpath(os.path.join(d, n))
            if p in skip or p in known or not n.endswith((".lua", ".c", ".h", ".py", ".sh", ".asm")):
                continue
            if "vendor" in os.path.relpath(p, scan).split(os.sep) or "tinyusb" in p:
                continue
            try:
                t = open(p, encoding="utf-8", errors="replace").read()
            except OSError:
                continue
            if not re.search(r"(?i)mailbox|REPORT_|LIST_BASE|SND_SEQ|mhkernel|midihello", t):
                continue
            if re.search(r"\\x21\\x02\\x70|0x02 and[\s\S]{0,80}?0x70", t):
                continue                    # it reads the map from the kernel's code (old kernels' as well)
            if re.search(r"(?i)\b0xFF00\b|\b0xFF80\b|\b0xFFA0\b|\bMB_BASE\s*=\s*0xFF00|install_read_tap\(\s*0xA000", t):
                notes.append(f"  look at  {os.path.relpath(p, scan)}: it names the screen kernel's old addresses "
                             "($FF00 mailbox, $FF80 reports, $A000 lists)? They are $8F00, $8F80 and $9000 now")
    return notes


def apply(sdk, dry, kernels=None):
    sdk = os.path.abspath(sdk)
    if not os.path.isdir(os.path.join(sdk, "firmware", "revc", "sdk")):
        raise Refused(f"{sdk}: no firmware/revc/sdk here: give a plugin's sdk/ (or the cart repository's root)")
    # a plugin's (or the kit's) sdk/: its parent has the MAME scripts; the cart repository's root has none
    root = os.path.dirname(sdk) if os.path.basename(sdk) == "sdk" else None
    used = uses_kernels(root) if root else set()
    want = kernels or {"screen", "frames"}
    texts, report, notes = {}, [], []
    known, done = set(), set()
    for kind in ("frames", "screen"):
        if kind not in want:
            continue
        # a kernel the plugin doesn't build with (a screen plugin's sdk/ has the frame kernel's
        # files as well) is left as it is, unless --kernel names it
        if kernels is None and used and kind not in used:
            report.append(f"  skip     the {'frame' if kind == 'frames' else 'screen'} kernel's files: the plugin "
                          "doesn't build with it (--kernel both patches them too)")
            continue
        part, part_report = dict(texts), []
        if kind == "frames":
            patch_files(sdk, SDK_FILES, part_report, part, kind)
            if root:
                own = own_kernels(root, sdk)
                if own:
                    raise Refused(f"{', '.join(own)}: the plugin's own kernel, served by cvframes' bus loop, reads "
                                  "its list at $C000. The quiet loop serves $C000-$CFFF from the kernel's bank, so it "
                                  "would read its own code there. Move its list to $9000-$9FFF (4K at most) first, "
                                  "then run this again")
            lua = LUA_FILES
        else:
            patch_files(sdk, SCREEN_SDK_FILES, part_report, part, kind)
            skip = {os.path.normpath(os.path.join(sdk, f[0])) for f in SDK_FILES + SCREEN_SDK_FILES}
            if root:
                skip.add(os.path.normpath(sdk))
            own_screen_copies(root or sdk, skip, part_report, part)
            lua = SCREEN_LUA_FILES
        if root:
            for rel, edits, marker, leftovers in lua:
                p = os.path.join(root, rel)
                known.add(os.path.normpath(p))
                if not os.path.exists(p):
                    continue
                s = part[p][1] if p in part else open(p, encoding="utf-8").read()
                serves = (r'install_read_tap\(0xC000, 0xFFFF, "' if kind == "frames" else
                          r'install_read_tap\(0xA000, 0xFFFF, "|offset >= 0xFFA0 and offset < 0xFFC0')
                if marker not in s and not re.search(serves, s):
                    part_report.append(f"  skip     {rel} (it doesn't serve the {'frame' if kind == 'frames' else 'screen'} kernel)")
                    continue
                new, state = patch_text(rel, s, edits, marker, leftovers)
                part[p] = (part[p][0] if p in part else s, new)
                part_report.append(f"  {state:8} {rel}")
        texts = part
        done.add(kind)
        report.append(f"  the {'frame' if kind == 'frames' else 'screen'} kernel:")
        report += ["  " + line for line in part_report]
    if root and "frames" in done:
        for d, dirs, files in os.walk(root):
            dirs[:] = [x for x in dirs if not x.startswith((".", "build")) and os.path.join(d, x) != sdk]
            for n in files:
                p = os.path.normpath(os.path.join(d, n))
                if n.endswith(".lua") and p not in known:
                    try:
                        t = open(p, encoding="utf-8", errors="replace").read()
                    except OSError:
                        continue
                    if re.search(r'install_read_tap\(\s*0x[cC]000\s*,\s*0x[fF]{4}\s*,\s*"', t):
                        notes.append(f"  look at  {os.path.relpath(p, root)}: it taps $C000 (a list served there?)")
                elif n.endswith((".c", ".h", ".S", ".cpp")) and "vendor" not in os.path.relpath(p, root).split(os.sep):
                    # plugin code that reads the bus pins itself and picks out A14:
                    # it takes $C000-$FFFF for the list (Vectrex's start watch)
                    try:
                        t = open(p, encoding="utf-8", errors="replace").read()
                    except OSError:
                        continue
                    if re.search(r"\bgpio_in\b", t) and re.search(r"\bGPIO_A14\b|\bA14_BIT\b|\bBIT\(\s*14\s*\)", t):
                        notes.append(f"  look at  {os.path.relpath(p, root)}: it reads the bus pins and picks out A14 "
                                     "(list reads at $C000-$FFFF?). The list is at $9000 now: A12 high, A13 and A14 low")
    if "screen" in done:
        skip = {os.path.normpath(os.path.join(sdk, f[0])) for f in SDK_FILES + SCREEN_SDK_FILES} | set(texts)
        if root:
            skip.add(os.path.normpath(sdk))
        notes += screen_notes(root or sdk, skip, known)
    if not dry:
        for p, (old, new) in texts.items():
            if new != old:
                with open(p, "w", encoding="utf-8") as f:
                    f.write(new)
    return report, notes


# ---- --check ---------------------------------------------------------------------------
LOOKUP_TAIL = bytes.fromhex("3a40624443 08")          # ands r2, r7; add r2, r12; lsrs r3, r0, #1
LOOKUP_QUIET = bytes.fromhex("40f3c022") + LOOKUP_TAIL  # sbfx r2, r0, #11, #1 (A12)
LOOKUP_OLD = bytes.fromhex("40f30022") + LOOKUP_TAIL    # sbfx r2, r0, #8, #1 (A14)
KERNEL_SEQ = bytes.fromhex("f6f06f7e21")                # or $F0; ld l,a; ld a,(hl); ld hl,LIST


# the screen kernel in a build: cvkernel.c serves rom_image.h, the kernel's
# 32K permuted for the cart's pins (bin2h_revc.py), so it is found by its
# header (55 AA, and JP at the NMI vector $8021) and read back through
# hw3/pins.py's order
REVC_ADDR = [0, 1, 2, 11, 3, 10, 4, 13, 14, 5, 6, 12, 7, 9, 8]
REVC_DATA = [2, 1, 3, 0, 4, 5, 6, 7]


def load_pins():
    """the cart's pin order, ADDR_GPIO and DATA_GPIO, from hw3/pins.py in the SDK beside this script
    (rev C's, which v4 keeps, if there's none)"""
    here = os.path.dirname(os.path.abspath(__file__))
    for p in (os.path.join(here, "..", "sdk", "hw3", "pins.py"), os.path.join(here, "..", "hw3", "pins.py")):
        try:
            t = open(p, encoding="utf-8").read()
        except OSError:
            continue
        a = re.search(r"^ADDR_GPIO\s*=\s*\[([\d,\s]+)\]", t, re.M)
        d = re.search(r"^DATA_GPIO\s*=\s*\[([\d,\s]+)\]", t, re.M)
        if a and d:
            return [int(x) for x in a.group(1).split(",")], [int(x) for x in d.group(1).split(",")]
    return REVC_ADDR, REVC_DATA


def screen_kernels(b, pins):
    """the screen kernels' maps in a built file: [(mailbox, list)]"""
    addr, data = pins

    def idx(a):
        return sum(1 << g for g, line in enumerate(addr) if a >> line & 1)
    perm = [sum(1 << k for k, bit in enumerate(data) if v >> bit & 1) for v in range(256)]
    unperm = [0] * 256
    for v in range(256):
        unperm[perm[v]] = v
    at = [idx(a) for a in range(0x400)]
    i1, i21, head = at[1], at[0x21], bytes([perm[0x55]])
    found, i = [], b.find(head)
    while 0 <= i and i + 0x8000 <= len(b):
        if b[i + i1] == perm[0xAA] and b[i + i21] == perm[0xC3]:
            code = bytes(unperm[b[i + x]] for x in at)
            s = code.find(b"\x21\x02\x70\xbe\xc8")             # LD A,(SND_SEQ) / LD HL,$7002 / CP (HL) / RET Z
            m = re.search(rb"\x21(..)\xe5\xcd", code, re.S)     # run_list: LD HL,LIST / PUSH HL / CALL
            if s >= 3 and code[s - 3] == 0x3A and m:
                found.append((code[s - 2] | code[s - 1] << 8, m.group(1)[0] | m.group(1)[1] << 8))
                i = b.find(head, i + 0x8000)
                continue
        i = b.find(head, i + 1)
    return found


def check(path, pins):
    """[(status, line)]: status 0 quiet, 1 old or mixed, 2 no kernel of either kind"""
    b = open(path, "rb").read()
    out = []
    lists, i = [], b.find(KERNEL_SEQ)
    while i >= 0:
        if i + 7 <= len(b):
            lists.append(b[i + 5] | b[i + 6] << 8)
        i = b.find(KERNEL_SEQ, i + 1)
    q, o = b.count(LOOKUP_QUIET), b.count(LOOKUP_OLD)
    if not lists and (q or o):
        out.append((1, f"{path}: NOT checked: cvframes' bus loop (LOOKUP on {'A12' if q else 'A14'}) with a kernel of "
                       "its own, not the SDK's gbkernel: see where that kernel reads its list (Dragon's Lair's dlkernel "
                       "reads $C000)"))
    elif lists:
        at = ", ".join(sorted({f"${a:04X}" for a in lists}))
        loop = (f"LOOKUP on A12 x{q}" if q else "") + (" and " if q and o else "") + (f"LOOKUP on A14 x{o}" if o else "")
        if not loop:
            loop = "no cvf_serve2 LOOKUP (built without cvframes_serve2(): the C loop, not checked)"
        quiet = set(lists) == {0x9000} and q > 0 and o == 0
        out.append((0 if quiet else 1, f"{path}: {'quiet' if quiet else 'NOT quiet'}: the frame kernel's list at {at}; {loop}"))
    for mb, lst in screen_kernels(b, pins):
        quiet = mb == 0x8F00 and lst == 0x9000
        out.append((0 if quiet else 1, f"{path}: {'quiet' if quiet else 'NOT quiet'}: the screen kernel's mailbox at "
                                       f"${mb:04X}, its list at ${lst:04X}" + ("" if quiet else " (quiet: $8F00 and $9000)")))
    if not out:
        out.append((2, f"{path}: no kernel found (neither the frame kernel nor the screen kernel: a kernel of its own, or not a plugin)"))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("sdk", nargs="?", help="the SDK copy to patch (a plugin's sdk/)")
    ap.add_argument("--dry-run", action="store_true", help="say what it would do, write nothing")
    ap.add_argument("--check", nargs="+", metavar="FILE", help="built .elf or .CVP files to check")
    ap.add_argument("--kernel", choices=["screen", "frames", "both"],
                    help="patch only this kernel's files (default: the ones the plugin builds with, and the other "
                         "too if its files are ones this script knows)")
    a = ap.parse_args()
    if a.check:
        pins = load_pins()
        seen = set()
        for p in a.check:
            for st, line in check(p, pins):
                print(line)
                seen.add(st)
        sys.exit(1 if 1 in seen else 2 if 2 in seen else 0)
    if not a.sdk:
        ap.error("give an SDK directory, or --check FILE")
    try:
        kernels = None if not a.kernel else {"screen", "frames"} if a.kernel == "both" else {a.kernel}
        report, notes = apply(a.sdk, a.dry_run, kernels)
    except Refused as e:
        print(f"apply_quiet: REFUSED, nothing written: {e}")
        sys.exit(1)
    print(f"apply_quiet: {os.path.abspath(a.sdk)}{' (dry run)' if a.dry_run else ''}")
    for line in report + notes:
        print(line)
    print("apply_quiet: done" + (", with files to look at" if notes else ""))


if __name__ == "__main__":
    main()
