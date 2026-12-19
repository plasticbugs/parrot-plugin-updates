#!/usr/bin/env python3
"""quiet_agree.py: shows that the quiet layout (the frame kernel's, and the
screen kernel's) went into the kit's sdk/ and the cart repo as the same
change.

    tools/quiet_agree.py KIT KIT_BASE CART CART_BASE

KIT is this kit's checkout and KIT_BASE the commit before the change; CART
the cart repo and CART_BASE its commit before the change. For each file
tools/apply_quiet.py edits, it compares the change made in each (the lines
taken out and put in, without context): IDENTICAL, or the two changes
side by side. It also counts the lines where kit and cart differed before
and after, which must not grow. Exits 1 if any change differs."""
import difflib
import os
import subprocess
import sys

FILES = ["gbcv/kernel/gbkernel.asm", "firmware/revc/sdk/cvfserve.S", "firmware/revc/sdk/cvframes.c",
         "firmware/revc/sdk/cvframes.h", "firmware/revc/sdk/test/cvframes_sim.py",
         # the screen kernel's
         "firmware/revc/midihello/midihello.asm", "firmware/revc/midihello/mailbox.h",
         "firmware/revc/midihello/pad.h", "firmware/revc/sdk/cvkernel.c", "firmware/revc/sdk/cvkernel.h",
         "firmware/revc/sdk/cvscreen.c", "firmware/revc/sdk/cvscreen.h", "firmware/revc/sdk/test/cvkernel_sim.py"]


def show(repo, rev, path):
    r = subprocess.run(["git", "-C", repo, "show", f"{rev}:{path}"], capture_output=True, text=True)
    return r.stdout


def change(a, b):
    return [l for l in difflib.unified_diff(a.splitlines(), b.splitlines(), n=0, lineterm="")
            if not l.startswith(("---", "+++", "@@"))]


def main():
    if len(sys.argv) != 5:
        print(__doc__)
        return 2
    kit, kbase, cart, cbase = sys.argv[1:]
    same_all = True
    for f in FILES:
        kb, cb = show(kit, kbase, "sdk/" + f), show(cart, cbase, f)
        if not cb and not os.path.exists(os.path.join(cart, f)):
            print(f"{f}: not in the cart repo (the kit's alone)")
            continue
        try:
            ka = open(os.path.join(kit, "sdk", f)).read()
            ca = open(os.path.join(cart, f)).read()
        except OSError as e:
            print(f"{f}: {e.strerror}")
            same_all = False
            continue
        dk, dc = change(kb, ka), change(cb, ca)
        # where the before-states already differed, the changed lines may carry
        # that difference too: compare them as changes to lines that match
        same = dk == dc
        same_all &= same
        pre = sum(1 for l in change(cb, kb) if l[:1] in "+-")
        post = sum(1 for l in change(ca, ka) if l[:1] in "+-")
        print(f"{f}: the change {'IDENTICAL' if same else 'DIFFERS'} ({len(dk)} lines); "
              f"kit vs cart: {pre} lines differ before, {post} after")
        if not same:
            for l in difflib.unified_diff(dk, dc, "kit", "cart", lineterm="", n=1):
                print("    " + l)
    print("all identical" if same_all else "NOT all identical: see above")
    return 0 if same_all else 1


if __name__ == "__main__":
    sys.exit(main())
