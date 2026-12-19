# Writing READMEs, release notes and comments people will read

Public text (README.md, CART-README.md, RELEASE_NOTES.md, a script's
header comment, an issue for the plugins site) should read like a person
wrote it. Run the `humanizer` skill on it if it's installed.

## The style

- Short, plain, friendly sentences with "you" and "we". Say what the
  reader does, and why when it helps.
- Name the subject in each sentence: "The game saves your best score",
  not "Saves your best score".
- Write about people as they and them.
- No dashes as punctuation. Use a full stop, a comma, or a colon before
  an explanation or a list.
- No chains of colons or semicolons joining fragments.
- Don't write "own", "owns" or "owned" about software or hardware ("its
  own folder", "the app owns the save"). Say "its folder", "the app's
  save".
- No taglines, no selling, no "seamless", "powerful" or "simply".
- No advice about how to read the text.
- No lecturing or curt orders ("Never X."). Say what happens and what to
  do.
- Use the cart's words: SD card, game pad, USB devices, Home screen,
  launch, highlight, pin.
- American spelling in public text ("color", "license"). The kit's
  docs and code comments are in British spelling, so follow the file
  you're in.

## A README for an app

1. What it is, in a sentence or two.
2. The controls, one per line.
3. What goes on the SD card, if anything, and where its saves go.
4. Credits: Lua (MIT, <https://www.lua.org>), the Parrot Cart SDK (MIT),
   and anything else that isn't the author's, each with its license and
   a link. A game that's someone else's gets the trademark line
   (`docs/readme-spec.md`).
5. The license, and a link to the source.

`CART-README.md` is the same, shorter, for a 30 column screen. Preview it
with `python3 sdk/firmware/revc/sdk/cvreadme.py CART-README.md`.

## Release notes

A few lines: what changed for the player, and whether it needs a newer
Lua plugin or cart firmware. No commit lists.

## Nothing personal

No real names except the author's chosen credit, no email addresses, no
paths from someone's computer (a home folder on a Mac or Windows), no card
serial numbers. Check a release with the `parrot-cart-plugin` skill's
`scripts/check-release.py`.
