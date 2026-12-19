# Shipping a Lua script or app

There are two ways to give people a Lua program. Both run the same code.

| | A script | An app |
|---|---|---|
| What people get | a `.lua` file (and any files it reads) | a `.CVP` |
| Where it goes | `/Lua` on the card | `/PLUGINS` on the card |
| How it starts | the Lua plugin's list (Ctrl+O, or keypad 2), then run | from Apps on Home, by name, with its icon |
| Its saves | beside the script | in its `HOME` folder |
| Needs | the Lua plugin (LUA.CVP) on the card | nothing else |
| Good for | sharing quickly, people who want to read and change it | a finished game or tool |

## A script

- One file is easiest. A script that `require`s others ships them in the
  same folder.
- Say which Lua plugin version it needs if it uses something new. The
  released LUA.CVP 0.1.10 has `lines()` and `volume()` but not
  `file.mkdir` or `file.delete`, so check for new functions with
  `rawget` (`saves.md`).
- Put a comment block at the top: what it is, the controls, and who
  made it. People will open it in the editor.

## An app

### Make it

`tools/new-plugin.py --lua` turns a script into an app: a copy of the kit
made into a plugin, with the script as `src/main.lua` byte for byte, the
CMake lines, tests, READMEs to fill in and these skills.

```sh
# a script you have
tools/new-plugin.py --lua game.lua --name "Star Garden" --by "Ann Lee" \
    --id annlee.stargarden --home "/Star Garden" \
    --about "Plant stars and watch them grow." \
    --files levels.lua tiles.txt \
    --play "1000:joy=fire 1100:joy= 1500:joy=right 2500:joy=" --ms 6000 \
    --save GARDEN.SAV

# a new app, from a starter script
tools/new-plugin.py --lua --name "Star Garden" --by "Ann Lee"
```

| Option | What it does |
|---|---|
| `--lua [SCRIPT]` | the app's main script, copied as it is. Without one, a starter script that moves a square, beeps and counts its runs in a save |
| `--files ...` | more files: scripts for `require`, data for `file.read`. They keep their places beside the script |
| `--name`, `--by`, `--id`, `--about`, `--file` | as for any plugin (the `parrot-cart-plugin` skill, "Start a plugin"). `--file` is the `.CVP`'s name, 8 letters at most |
| `--home` | the app's folder on the card (default `/` and the name). Relative file names go here |
| `--features` | the USB features. Left out, they're the ones the script calls: `pad(` gives pads, `key(` a keyboard, `mouse(` a mouse, `midi.send` or `midimessage` MIDI |
| `--play`, `--ms` | the tests' input and how long each run is (default: a second past the last input, 3 s at least) |
| `--save NAME` | the file the app saves in HOME by the end of a run, which the card tests check |
| `--clash-ok` | the tests allow colour clash, and nothing else (`testing.md`) |
| `--readme`, `--cart-readme` | use these files for `README.md` and `CART-README.md` |
| `--out DIR`, `--here` | where it writes, as for any plugin |
| `--git` | makes it a repository and commits it, with your git identity (`git config user.name` and `user.email`). Set those first, with GitHub's no-reply email for a public repository: the summary says who the commit is by |

It reads the script to pick the features and to see whether it calls
`file.mkdir`, and says what it found. Check the summary it prints.

### What it writes

- `CMakeLists.txt` with `cvcart_features(TARGET PSRAM CARD ...)`,
  `parrotcart_lua(TARGET MAIN src/main.lua FILES ... HOME ...)` and
  `cvcart_plugin(... HOME ... README CART-README.md)`. No `OPENS`: an
  app doesn't open files from the menu.
- `src/main.lua`, the other files, and `src/icon.txt`.
- `README.md`, `CART-README.md` and `RELEASE_NOTES.md` to fill in.
- tests in `test/run.sh` and `sim/test.sh` (`testing.md`), and the Build
  workflow's list of them.
- this skill and `parrot-cart-plugin`, in `.claude/skills/`.

### Build and try it

```sh
sim/lua.sh .                                       # play it as the cart starts it
NO_MAME=1 test/run.sh game game-card game-nohome   # the tests
cmake -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk && ninja -C build
```

The build's last line names the `.CVP` and how much fast memory is left
(`budgets.md`). Hand over the `.CVP` for `/PLUGINS`. An app that calls
`file.mkdir` makes its HOME. For one that doesn't, say which folder to
make on the card.

### The script inside the app

- The scripts are built in, so the app needs nothing on the card but
  its saves. `require`, `loadfile`, `file.read` and `file.size` find them
  by their path from `main.lua`'s folder.
- Built-in scripts are stored deflated when that saves room
  (`budgets.md`). Nothing changes for the script.
- A file name without a folder that isn't built in is looked for in
  HOME on the card.

## README, CART-README and icons

- `README.md` is for GitHub and the plugins site. `CART-README.md` is
  what the cart shows on the app's page, 30 columns wide, so keep it
  short: what it is, the controls as a list, credits. Preview it with
  `python3 sdk/firmware/revc/sdk/cvreadme.py CART-README.md`.
- Credits: the app contains Lua (MIT, <https://www.lua.org>) and the
  Parrot Cart SDK. `docs/readme-spec.md` has the rest, with the
  trademark line for a game that's someone else's.
- Write them in the house style (`public-text.md`).
- The icon is `src/icon.txt`, 8x8 (`docs/icons.md`). Draw something that
  reads as the game at that size.
- Screenshots: `sim/lua.sh . --headless --ms 4000 --shot
  screenshots/screenshot-1.png` (256x192, under 100 KB, up to three).

## Versions and releases

- `VERSION` in `cvcart_plugin(...)`. Start at 0.1.0, and raise it for
  every release.
- `RELEASE_NOTES.md`: what changed, in a few plain lines.
- The release steps are every plugin's: `docs/release-checklist.md`, and
  "Release it and get it listed" in the `parrot-cart-plugin` skill,
  including its `scripts/check-release.py`.
- Never commit built `.CVP` files, saves, ROMs or art that isn't the
  author's. Pushing, tagging and listing act on the user's accounts:
  prepare them and hand over the commands.
