#!/usr/bin/env python3
"""mkdips.py -- an arcade set's DIP switches as lib/dips's table, from MAME.

    tools/mkdips.py SET --title "DIG DUG" [-o src/digdug_dips.h] [options]

It reads `mame -listxml SET` (or --xml FILE, a copy of that) and writes a
header with `static const dips_game_t SET_dips`: the switches worth a
player's time, each with MAME's settings, values, defaults and conditions,
named in the cart's 8x8 font. Include it in the one file that sets up the
page (lib/dips/README.md).

Left out unless --show names them: switches a player shouldn't change on
the cart, or that the plugin decides (Cabinet, Service Mode, Freeze, Flip
Screen, Rack Test, cheats, Unused and Unknown ones, MAME's video and
monitor settings), and Coin B: the cart's coin keys are coin 1's, so the
second slot's price changes nothing. Their bits stay as the plugin sets
them. A kept switch's settings that MAME marks as a cheat (Time Pilot's
Lives "255 (Cheat)") are left out too, unless --show names the switch or
the setting is the factory's.

The card's file is <set>.dip, named after the plugin's first NEEDS file
(lib/dips/dipscard.h), which the menu makes by that name: the set must be
that file's name, or a clone of the set of that name (mariof, whose ROMs
are in mario.zip). Run in the plugin's folder, the tool checks it against
CMakeLists.txt's NEEDS (or --need /ARCADE/digdug.zip). The table's set is
the file's name (mario for mariof), so the file is the menu's either way.

The game's switches come first, the plugin's (--extra) next, and the
coins' last, in MAME's order. The plugin's settings share one more port,
each at the next bits it needs, and the header names it (SET_dips_EXTRA)
and each one's mask (SET_dips_GEAR_SHIFT), for dips_port(). Use it for
a setting the board keeps in its NVRAM, which the plugin then writes
there itself (Spy Hunter's coins), or for one the cabinet never had
(its automatic gears). Names go to DIPS_NAME_MAX (11) characters and labels to DIPS_LABEL_MAX
(17), upper case, in the font's characters. Long ones are shortened a
step at a time ("Coins" COIN, "Credits" CRED, ", " ","), each step for all
of a switch's labels so they read alike, the last "+70K" for "Every 70K";
what still doesn't fit stops the
run with a list, for --name and --label:

    --name "Allow Continue=CONTINUE"
    --label "30K, 120K, Every 120K=30K,120K,+120K"
    --hide "Demo Sounds"   --show "Rack Test (Cheat)"
    --live                 the game reads its switches as it runs (no restart)
    --extra "GEAR SHIFT=RIGHT FIRE,AUTOMATIC"
                           a setting of the plugin's, on one more port
                           after MAME's (the first label is the default)
    --need PATH            the plugin's first NEEDS file (default: from ./CMakeLists.txt)
    --var NAME             the table's name (default SET_dips)

MAME runs only to list the set (-listxml starts no machine), with SDL's
dummy video driver all the same.
"""
import argparse
import os
import re
import subprocess
import sys
import xml.etree.ElementTree as ET

NAME_MAX, LABEL_MAX, LINES_MAX, TITLE_MAX = 11, 17, 15, 20
HIDE = re.compile(r"^(cabinet|service( mode)?|freeze|demo freeze mode|flip screen|unused|unknown|rack test.*|"
                  r"video hardware|monitor|interlace mode|copyright|engineering mode|sound test|.*\(cheat\).*|"
                  r".*\bcheat\b.*|infinite lives|unlimited .*|coin b|ld player)$", re.I)
CHEAT = re.compile(r"\bcheat\b", re.I)
FONT = set(chr(c) for c in range(32, 96)) - set('"$%;<=>@[\\]^')
NAMES = {"ALLOW CONTINUE": "CONTINUE", "STARTING SHIELDS": "SHIELDS", "PHOTON TORPEDOES": "TORPEDOES",
         "DIFFICULTY OF EXTRA": "EXTRA", "BONUS CREDIT FOR DIAMOND": "DIAMOND", "JEDI-LETTER MODE": "JEDI LETTER",
         "BONUS COIN ADDER": "COIN ADDER", "MINIMUM PLAYS": "MIN PLAYS", "PRACTICE RANK": "PRACTICE",
         "EXTENDED RANK": "EXTENDED", "FINISH BONUS": "FINISH", "BONUS SHIELDS": "BONUS SHLD",
         "COIN SLOTS": "SLOTS", "DIFFICULTY MODE": "DIFF MODE", "PAY AS YOU GO": "PAY AS GO",
         "2 CREDITS/FREE PLAY": "FREE PLAY", "SOUND EVERY 8 ATTRACTS": "ATTRACT SND",
         "PAY AS YOU GO OPTIONS": "PAYG OPTION", "YEAR DISPLAY": "YEAR"}
STEPS = [(r",\s+", ","), (r"\bCOINS\b", "COIN"), (r"\bCREDITS\b", "CRED"), (r"\bCREDIT\b", "CRED"),
         (r"\s+AND\s+", " & "), (r"\bGAMES\b", "GAME"), (r"\bEACH\b", "PER"),
         (r"(,| & )EVERY ", " +")]


def font(s):
    s = s.upper().replace('"', "'")
    return "".join(c if c in FONT else "?" for c in s)


def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("set")
    ap.add_argument("--title", required=True)
    ap.add_argument("--xml")
    ap.add_argument("-o", "--out")
    ap.add_argument("--var")
    ap.add_argument("--name", action="append", default=[])
    ap.add_argument("--label", action="append", default=[])
    ap.add_argument("--hide", action="append", default=[])
    ap.add_argument("--show", action="append", default=[])
    ap.add_argument("--live", action="store_true")
    ap.add_argument("--need")
    ap.add_argument("--extra", action="append", default=[])
    a = ap.parse_args()

    if a.xml:
        text = open(a.xml, encoding="utf-8").read()
    else:
        env = dict(os.environ, SDL_VIDEODRIVER="dummy")
        text = subprocess.run(["mame", "-listxml", a.set], capture_output=True, text=True, env=env, check=True).stdout
    root = ET.fromstring(text)
    machine = next((m for m in root if m.get("name") == a.set), None)
    if machine is None:
        sys.exit("mkdips.py: MAME has no set %s" % a.set)

    need = a.need
    if not need and os.path.exists("CMakeLists.txt"):
        m = re.search(r"\bNEEDS\s+\"?(/[^\s\")]+)", open("CMakeLists.txt", encoding="utf-8").read())
        need = m.group(1) if m else None
    fileset = a.set                     # the file's name: <fileset>.dip
    if need:
        stem = need.rsplit("/", 1)[-1].split(".")[0]
        parent = machine.get("cloneof") or ""
        if stem.lower() == parent.lower():
            fileset = stem              # a clone in its parent's zip (mariof in mario.zip)
        elif stem.lower() != a.set.lower():
            sys.exit("mkdips.py: the set is %s, but the plugin's first NEEDS file is %s: the menu makes %s.dip "
                     "beside it, and the plugin reads that (give the set by that name or a clone of it, or --need)" %
                     (a.set, need, stem))
    names = dict(x.split("=", 1) for x in a.name)
    labels = dict(x.split("=", 1) for x in a.label)
    hide = {x.lower() for x in a.hide}
    show = {x.lower() for x in a.show}

    fields = []                         # (tag, mask, name, [(value, label, default, cond)])
    for f in machine:
        if f.tag not in ("dipswitch", "configuration"):
            continue
        vals = []
        for v in f:
            if v.tag not in ("dipvalue", "confsetting"):
                continue
            c = v.find("condition")
            cond = (c.get("tag"), int(c.get("mask")), c.get("relation"), int(c.get("value"))) if c is not None else None
            vals.append((int(v.get("value")), v.get("name"), v.get("default") == "yes", cond))
        fields.append((f.get("tag"), int(f.get("mask")), f.get("name"), vals, f.tag))

    def wanted(tag, name, kind):
        n = name.lower()
        if n in hide:
            return False
        if n in show:
            return True
        if HIDE.match(name):
            return False
        # MAME's configurations are switches only on a port that has DIP switches
        return kind == "dipswitch" or any(t == tag and k == "dipswitch" for t, _, _, _, k in fields)

    kept = [f for f in fields if wanted(f[0], f[2], f[4])]
    if not kept:
        sys.exit("mkdips.py: %s has no switches for the page (MAME lists %d, all left out)" % (a.set, len(fields)))
    # the game's own settings first, then the coins', each in MAME's order
    coin = re.compile(r"coin|credit|free play|slots|pay as you go|minimum plays", re.I)
    kept = [f for f in kept if not coin.search(f[2])] + sorted((f for f in kept if coin.search(f[2])), key=lambda f: f[2])
    tags = []
    for f in kept:
        if f[0] not in tags:
            tags.append(f[0])
    # the plugin's settings: one more port, each at the next bits it needs, after the game's
    own, bit = [], 0
    for x in a.extra:
        if "=" not in x or not x.split("=", 1)[1]:
            sys.exit('mkdips.py: --extra "%s": give it as "NAME=LABEL,LABEL"' % x)
        name, labs = x.split("=", 1)
        labs = labs.split(",")
        if len(labs) < 2:
            sys.exit('mkdips.py: --extra "%s": two settings at the least' % x)
        bits = (len(labs) - 1).bit_length()
        if bit + bits > 8:
            sys.exit("mkdips.py: --extra: the plugin's settings need more than the 8 bits of a port")
        mask = ((1 << bits) - 1) << bit
        own.append(("extra", mask, name, [(i << bit, l, i == 0, None) for i, l in enumerate(labs)], "extra"))
        bit += bits
    if own:
        games = [f for f in kept if not coin.search(f[2])]
        kept = games + own + kept[len(games):]
        fields += own
        tags.append("extra")
    if len(tags) > 4:
        sys.exit("mkdips.py: %d ports (%s): lib/dips takes 4" % (len(tags), " ".join(tags)))
    if len(kept) > LINES_MAX:
        sys.exit("mkdips.py: %d switches: the page shows %d (--hide some)" % (len(kept), LINES_MAX))
    defaults, shownm = [0] * len(tags), [0] * len(tags)
    for tag, mask, _, vals, _ in fields:          # each port's default: every switch on it, shown or not
        if tag in tags:
            d = next((v for v, _, dflt, _ in vals if dflt), None)
            if d is not None:
                defaults[tags.index(tag)] |= d & mask
    for tag, mask, _, _, _ in kept:
        shownm[tags.index(tag)] |= mask

    problems = []
    title = font(a.title)
    if len(title) > TITLE_MAX:
        problems.append("title %r: %d characters, %d at most" % (title, len(title), TITLE_MAX))
    sws, opts, cheats = [], [], []
    for tag, mask, name, vals, _ in kept:
        if name.lower() not in show:       # a cheat's settings out, but for the factory's
            cheats += ["%s: %s" % (name, l) for _, l, dflt, _ in vals if CHEAT.search(l) and not dflt]
            vals = [x for x in vals if not CHEAT.search(x[1]) or x[2]]
        nm = names.get(name) or NAMES.get(font(name)) or font(name)
        nm = font(nm)
        if tag == "extra":
            nm = font(name)
        if len(nm) > NAME_MAX:
            problems.append("name %r (%s): %d characters, %d at most: --name \"%s=...\"" % (nm, name, len(nm), NAME_MAX, name))
        labs = [font(labels.get(l, l)) for _, l, _, _ in vals]
        for pat, rep in STEPS:                    # shorten them all alike, a step at a time
            if all(len(x) <= LABEL_MAX for x in labs):
                break
            labs = [x if labels.get(l) else re.sub(pat, rep, x) for x, (_, l, _, _) in zip(labs, vals)]
        for x, (_, l, _, _) in zip(labs, vals):
            if len(x) > LABEL_MAX:
                problems.append("label %r (%s: %s): %d characters, %d at most: --label \"%s=...\"" %
                                (x, name, l, len(x), LABEL_MAX, l))
        first = len(opts)
        for (v, l, _, cond), lab in zip(vals, labs):
            if cond:
                ctag, cmask, rel, cval = cond
                if ctag not in tags:
                    problems.append("%s: a setting's condition is on %s, a port the page doesn't set" % (name, ctag))
                    cport = "DIPS_ALWAYS"
                else:
                    cport = str(tags.index(ctag)) + (" | DIPS_NE" if rel == "ne" else "")
                    if rel not in ("eq", "ne"):
                        problems.append("%s: condition %s" % (name, rel))
                opts.append("{%#04x, %s, %#04x, %#04x, %s}" % (v & mask, cport, cmask, cval & cmask, c_str(lab)))
            else:
                opts.append("{%#04x, DIPS_ALWAYS, 0, 0, %s}" % (v & mask, c_str(lab)))
        sws.append("{%s, %d, %#04x, %d, %d},   // %s %s" % (c_str(nm), tags.index(tag), mask, first, len(vals), tag, name))
    if problems:
        sys.exit("mkdips.py: " + a.set + ":\n  " + "\n  ".join(problems))
    if len(opts) > 255:
        sys.exit("mkdips.py: %d settings: 255 at most" % len(opts))

    var = a.var or re.sub(r"\W", "_", a.set) + "_dips"
    desc = machine.find("description").text
    out = ["// %s -- made by tools/mkdips.py from MAME %s's %s (%s); don't edit." %
           (os.path.basename(a.out) if a.out else var + ".h", mame_version(a), a.set, desc),
           "// Its ports: " + ", ".join("%d %s" % (i, t) for i, t in enumerate(tags)) + ".",
           *(["// The file: %s.dip (%s is a clone of %s, in its zip)." % (fileset, a.set, fileset)] if fileset != a.set else []),
           *(["// Cheats left out: " + "; ".join(cheats) + "."] if cheats else []),
           "// Command: tools/mkdips.py " + " ".join(sh(x) for x in sys.argv[1:]),
           "#pragma once", '#include "dips/dips.h"', ""]
    if own:
        out += ["// the plugin's settings: their port, and each one's bits on it",
                "#define %s_EXTRA %d" % (var, tags.index("extra"))]
        out += ["#define %s_%s %#04x" % (var, re.sub(r"\W+", "_", font(n)).strip("_"), m) for _, m, n, _, _ in own]
        out += [""]
    out += ["static const dips_switch_t %s_sw[] = {" % var]
    out += ["    " + s for s in sws]
    out += ["};", "", "static const dips_option_t %s_opt[] = {" % var]
    out += ["    " + o + "," for o in opts]
    out += ["};", "", "static const dips_game_t %s = {" % var,
            "    %s, %s, %d, %d, %s," % (c_str(title), c_str(fileset), len(tags), len(sws), "DIPS_LIVE" if a.live else "0"),
            "    {%s}," % ", ".join("%#04x" % d for d in defaults),
            "    {%s}," % ", ".join("%#04x" % m for m in shownm),
            "    %s_sw, %s_opt," % (var, var), "};", ""]
    text = "\n".join(out)
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text)


def sh(x):
    return x if re.match(r"^[\w./=-]+$", x) else "'" + x.replace("'", "'\\''") + "'"


def mame_version(a):
    if a.xml:
        return "(--xml)"
    try:
        v = subprocess.run(["mame", "-version"], capture_output=True, text=True,
                           env=dict(os.environ, SDL_VIDEODRIVER="dummy")).stdout.split()
        return v[0] if v else "?"
    except OSError:
        return "?"


if __name__ == "__main__":
    main()
