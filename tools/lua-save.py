#!/usr/bin/env python3
"""lua-save.py FILE [TEXT] -- a save a Lua script wrote with file.save():
"LSV1", the text's length (4 bytes, low byte first), the text, and room
for it to grow (lua/api.c). Prints what it holds, or exits 1 and says why
it isn't one. With TEXT, the save must hold exactly that.

The test runners use it (test/run.sh's card_lua_save, sim/test.sh's
lua_save_check), and it's handy for looking at a save on a card.
"""
import sys


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    try:
        d = open(sys.argv[1], "rb").read()
    except OSError as e:
        print(f"can't be read ({e.strerror})")
        sys.exit(1)
    if d[:4] != b"LSV1" or len(d) < 8:
        print("not a save from file.save(): it doesn't start with LSV1")
        sys.exit(1)
    n = int.from_bytes(d[4:8], "little")
    if n > len(d) - 8:
        print(f"a save that says it holds {n} bytes, in a file with room for {len(d) - 8}")
        sys.exit(1)
    text = d[8:8 + n].decode("latin-1")
    shown = text if len(text) <= 40 else text[:37] + "..."
    shown = shown.replace("\n", "\\n")
    if len(sys.argv) == 3 and text != sys.argv[2]:
        print(f'a save holding "{shown}", not "{sys.argv[2]}"')
        sys.exit(1)
    print(f'a save of {n} bytes (room for {len(d) - 8}): "{shown}"')


if __name__ == "__main__":
    main()
