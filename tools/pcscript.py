#!/usr/bin/env python3
"""pcscript.py -- tools/mame-compare's input scripts as test/host's
PC_SCRIPT words, and back, so a run on the models and a run in MAME can
take the same inputs.

  tools/pcscript.py to-pc MAP SCRIPT [--shift N]      prints the PC_SCRIPT words
  tools/pcscript.py to-mame MAP WORDS [--shift N]     prints the script's lines
                                                      (WORDS: the words, or @FILE)

MAP says which of the plugin's controls each MAME input is, a line each:

  # MAME's input   the control on the cart
  COIN1            key=*
  START1           key=1
  P1_UP            joy=up
  P1_BUTTON1       joy=fire
  P1_BUTTON2       pad=east
  P1_START         keydown=28

joy, joy2, pad and pad2 hold several names at once (joy=up+fire), key and
key2 one keypad key, and keydown=HEX a USB key (a keyup= lets it go). The
MAME names are a description's input names or a port's tag, as in the
script (tools/mame-compare/README.md, "The input script").

The times. A script's frame n is set as MAME's frame n ends, so the game
reads it in frame n+1. The models' TV frame is 16.683 ms (host.c's
FRAME_US) and a word reaches the plugin at the first frame that starts at
or after its time, so frame n becomes the time of frame n+1's start,
rounded down to the millisecond. That lines MAME's frames up with the
console's. When the plugin's game starts some frames after the console
does, --shift N moves every word N frames later (to-pc) or earlier
(to-mame). Words that the MAP doesn't name are left out of to-mame's
lines, with a line on the standard error saying which.
"""
import math
import sys

FRAME_US = 16683                        # test/host/host.c
GROUPS = ("joy", "joy2", "pad", "pad2")  # names held together, + between
KEYPADS = ("key", "key2")


def die(msg):
    print("pcscript.py: " + msg, file=sys.stderr)
    sys.exit(2)


def read_map(path):
    by_name, by_control = {}, {}
    for n, line in enumerate(open(path, encoding="utf-8"), 1):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) != 2 or "=" not in parts[1]:
            die(f"{path}:{n}: wanted a MAME input and a control, such as \"P1_UP joy=up\"")
        word, value = parts[1].split("=", 1)
        if word not in GROUPS + KEYPADS + ("keydown",) or not value:
            die(f"{path}:{n}: {parts[1]}? A control is joy=, joy2=, pad=, pad2=, key=, key2= or keydown=")
        if word in GROUPS and "+" in value:
            die(f"{path}:{n}: one name a line ({parts[1]})")
        by_name[parts[0]] = (word, value)
        by_control[(word, value.upper() if word == "keydown" else value)] = parts[0]
    return by_name, by_control


def ms_of(frame):
    return (frame + 1) * FRAME_US // 1000


def frame_of(ms):
    return -(-ms * 1000 // FRAME_US) - 1


def to_pc(by_name, script, shift):
    events = {}                         # frame: [(name, pressed)]
    for n, line in enumerate(open(script, encoding="utf-8"), 1):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) != 3:
            die(f"{script}:{n}: wanted \"frame name hex\"")
        frame, name, value = int(parts[0]), parts[1], int(parts[2], 16)
        if name not in by_name:
            die(f"{script}:{n}: {name} isn't in the map")
        events.setdefault(frame, []).append((name, value != 0))
    held = {w: [] for w in GROUPS}      # in the order pressed
    keypad = {w: [] for w in KEYPADS}
    words = []
    last = -1
    for frame in sorted(events):
        ms = ms_of(frame + shift)
        if ms < 0:
            die(f"frame {frame} with --shift {shift} is before the start")
        if frame < last:
            die("the script's frames go back in time")
        last = frame
        changed = []
        for name, down in events[frame]:
            word, value = by_name[name]
            if word == "keydown":
                words.append(f"{ms}:{'keydown' if down else 'keyup'}={value}")
                continue
            table = held if word in GROUPS else keypad
            if down and value not in table[word]:
                table[word].append(value)
            elif not down and value in table[word]:
                table[word].remove(value)
            if word not in changed:
                changed.append(word)
        for word in changed:
            if word in GROUPS:
                words.append(f"{ms}:{word}={'+'.join(held[word])}")
            else:                       # the last key pressed and still held
                words.append(f"{ms}:{word}={keypad[word][-1] if keypad[word] else ''}")
    return " ".join(words)


def to_mame(by_control, text, shift):
    lines, held, unnamed = [], {}, set()
    for w in text.split():
        if ":" not in w or "=" not in w:
            die(f"\"{w}\" isn't a PC_SCRIPT word (MS:WHAT=VALUE)")
        ms, rest = w.split(":", 1)
        word, value = rest.split("=", 1)
        frame = frame_of(int(ms)) - shift
        now = {}                         # the MAME names this word holds, and lets go
        if word in GROUPS or word in KEYPADS:
            names = [v for v in (value.split("+") if word in GROUPS else [value]) if v]
            for v in names:
                if (word, v) not in by_control:
                    unnamed.add(f"{word}={v}")
            want = {by_control[(word, v)] for v in names if (word, v) in by_control}
            for (cw, cv), mame in by_control.items():
                if cw == word:
                    now[mame] = mame in want
        elif word in ("keydown", "keyup"):
            key = ("keydown", value.upper())
            if key in by_control:
                now[by_control[key]] = word == "keydown"
            else:
                unnamed.add(f"keydown={value}")
        else:
            unnamed.add(word + "=")
        for mame, down in now.items():
            if held.get(mame, False) != down:
                if frame < 0:
                    die(f"{w} with --shift {shift} is before frame 0")
                lines.append(f"{frame} {mame} {'ff' if down else '00'}")
                held[mame] = down
    for u in sorted(unnamed):
        print(f"pcscript.py: left out (not in the map): {u}", file=sys.stderr)
    return "\n".join(lines)


def main(argv):
    if len(argv) > 1 and argv[1] in ("-h", "--help"):
        print(__doc__.strip())
        return
    shift = 0
    if "--shift" in argv:
        i = argv.index("--shift")
        if i + 1 >= len(argv):
            die("--shift needs a number of frames")
        shift = int(argv[i + 1])
        del argv[i:i + 2]
    if len(argv) != 4 or argv[1] not in ("to-pc", "to-mame"):
        die("usage: pcscript.py to-pc MAP SCRIPT | to-mame MAP WORDS|@FILE [--shift N] (--help: the rest)")
    by_name, by_control = read_map(argv[2])
    if argv[1] == "to-pc":
        print(to_pc(by_name, argv[3], shift))
    else:
        text = open(argv[3][1:], encoding="utf-8").read() if argv[3].startswith("@") else argv[3]
        print(to_mame(by_control, text, shift))


if __name__ == "__main__":
    main(sys.argv)
