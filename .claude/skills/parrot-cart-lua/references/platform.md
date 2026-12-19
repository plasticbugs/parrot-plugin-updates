# The platform, for a Lua script

What the ColecoVision does with what a script draws and plays, and how to
design for it. The functions themselves are in `docs/lua.md`.

## How a picture reaches the TV

The script draws into a 256x192 picture on the cart. After each `draw()`
the cart compares it with what the TV shows and sends the console a list
of the changes. The console's Z80 copies the list into the video chip (a
TMS9918A), then asks for the next. So:

- Drawing costs the cart's time. Changing the picture costs the
  console's time, and that is what sets the picture rate
  (`budgets.md`).
- Redrawing the same thing in the same place is free for the console.
- `draw(cleared)`: `cleared` is true when the picture starts from black
  (the first picture, after an error screen or the editor, and when the
  console asks for the whole picture again). Otherwise the picture the
  script drew last time is still there, so a heavy background can be
  drawn when `cleared` is true and left alone, with only the moving
  parts drawn after (`lua/examples/colours.lua`).

## Colour clash

The video chip keeps two colours for each run of 8 pixels along a row
(pixels 0 to 7, 8 to 15 ...). Draw a third and the cart has to turn it
into one of the other two, so a shape changes colour or picks up a smear
where it crosses another. Colour 0 counts as black.

Design it out before writing draw code:

1. **One background colour** for most of the screen, usually black. Then
   each 8-pixel run has one colour left over for whatever is drawn there.
2. **Give each area one drawing colour.** A score bar in yellow on blue,
   the playfield in white on black. Put the edges of areas, panels and
   boxes on the 8-pixel grid: `x` a multiple of 8, and a width that is
   one too.
3. **Anything with more than one colour that moves is sprites.** Sprites
   have no clash, and two sprites on top of each other make a two-colour
   object (it costs two of the 4 a row allows).
4. **Things that cross in different colours clash where they cross.** A
   game of lines (vectors, lasers, ropes) can't avoid it everywhere.
   Keep the important things (the player, the score) in sprites or in a
   separate band, and accept small smears where lines cross. Tell
   the tests with `--clash-ok` (`testing.md`).
5. **Text** sits in a 6x8 box, and runs are 8 wide, so a line of text
   always shares runs with what's beside it. Keep each line of text on
   one background, and make a panel behind text 8 rows high (16 at
   scale 2) and on the grid. `docs/lua.md`, "The screen", has the
   detail about letters with tails.
6. **Dark colours on black** (`DARK_BLUE`, `DARK_RED`, `DARK_GREEN`) are
   hard to see on a TV. Bright on dark reads best: `WHITE`, `YELLOW`,
   `CYAN`, `LIGHT_GREEN` on `BLACK` or `DARK_BLUE`.

Find clashes before a console does. The simulator prints the first one in
each picture with its place and its three colours, and `--strict` stops
there. The models' tests fail on them. `lua/test/cartstub.lua` counts them
in `cart.clash` on a computer.

## Sprites

32 sprites, sprite 1 in front, each one colour. Shapes are all 8x8 or all
16x16. The console shows **4 sprites on a row** of the TV and drops the
rest on that row. With `zoom(true)` each covers twice the rows, so they
meet more often.

- Use them for whatever moves: the player, enemies, shots, a cursor.
- More than four things can share a row in many games (a row of enemies,
  shots in a line). Rotate which sprite numbers they get each frame, so a
  different one drops out each time and each flickers instead of one
  vanishing. Check how it looks on a console.
- A sprite's `x, y` is its top left corner, and drawing it off the edge
  is fine.
- Moving a sprite costs the console a few bytes. Moving a drawn shape
  costs every 8-pixel run it leaves and enters.

## Text

`print` uses the SDK's 6x8 font, 42 letters across, and gives back the
`x` after the last letter. To right-align a number, subtract
`#text * 6 * scale` from the right edge. `print(text)` with no place
writes on the next line down, which is handy for a debug screen, and in
the simulator it goes to the terminal too.

## Drawing quickly

- `cls`, `rectfill` and big boxes fill 8 pixels at a time: `cls()` takes
  about 0.6 ms on the cart.
- `pset` and `line` are per pixel, about 0.006 to 0.011 ms each. A few
  hundred a frame is fine. A full screen of them isn't.
- `lines(points, x, y, colour, angle, scale)` draws a whole shape in one
  call, turned and sized, for about 0.03 ms. Build each point list once,
  at the top of the file, never in `draw()`. `false` in the list lifts
  the pen.
- `image` and `blit` are for small pictures. Make each `image` once and
  `blit` it many times.

## Sound

The SN76489 has three tone voices (1 to 3, at least 110 Hz) and a noise
voice (4). A sound's `time` counts updates, 60 to a second. Without one it
plays until changed.

- **Share the voices on purpose.** Music on voices 1 and 2, effects on 3
  and the noise is a common split. An effect that takes a music voice
  should give it back when it ends.
- Noise kinds 4 and 8 follow voice 3's pitch, so voice 3 can't play music
  while they're in use.
- **Envelopes**: start a note, then lower it with `volume(voice, level)`
  over a few updates (a table of levels stepped in `update()`). It doesn't
  restart the note, so it sounds like a pluck or a fade.
- **Chords** on one voice: switch between two or three notes every two or
  three updates (an arpeggio).
- **Music**: a table of `{note, updates}` rows, stepped in `update()`.
  Never play sound from `draw()`: it runs less often than `update()` when
  the picture is busy.
- **Loudness**: 15 is full volume. A game that keeps all four voices at
  15 is louder than a ColecoVision cartridge. Ask for a listen on a
  console next to a cartridge (`docs/testing.md`, "How loud").

## The controls

- `btn`, `btnp`: the stick and the two fire buttons. `keypad`,
  `keypadp`: the keypad. A USB pad counts as the controller too: B is
  `fire`, A is `fire2`, X and Y are `*` and `#`.
- **The keypad as eight directions**: 1 to 9 around 5 (`1` up and left,
  `2` up, `3` up and right ...) is a second stick. Vector Storm moves
  with the stick and fires eight ways with the keypad.
- **Reserved**: holding both fire buttons and `*` for two seconds (Select
  and Start on a USB pad) goes back to the menu, and so does RESET. In
  the Lua plugin, a script started from the editor stops when `*` is held
  for two seconds or Esc is pressed. Use `*` and `#` as taps.
- **One controller.** Controller 2 can't be read from Lua. A second
  player uses a USB pad: `pad(2)`, and `pad(1)` is the first USB pad.
- A USB keyboard: `key(name)` for held keys, `keypressed(key, char)` for
  typing.
- The simulator's keys and pads are in `docs/simulator.md`, "Keys". A
  game pad there works the controller as the cart takes a USB pad, so a
  script that reads both `pad(1)` and `btn()` sees each press in both,
  as it would on the cart. Read one or the other for the same action.
