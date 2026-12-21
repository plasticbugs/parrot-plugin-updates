"""test/e2e/check.py IMAGE WORK [expect ...] -- a card image after a run, read
with the kit's tools/cardcat.sh (the cart's own file system code): each .CVP
under /PLUGINS with its ID and version, and the expectations, each one
FAIL or not. The last line is CHECK OK or CHECK FAILED n.

  ID=VERSION        one .CVP with that ID: the site's release, byte for byte
  ID=file:F         one .CVP with that ID, the same bytes as the file F here
  ID=one:F,G        one .CVP with that ID, the same as F or as G
  ID=any:F,G        at least one .CVP the same as F or as G (a cut card)
  clean             no .PART, .OK or -NEW.CVP left
  fw                /PARROTCART.UF2 is the shop's
  nofile:/PATH      no such file
  has:/PATH         a file there
  dir:/PATH         a folder there"""
import hashlib, json, os, re, subprocess, sys

img, work = sys.argv[1], sys.argv[2]
here = os.path.dirname(os.path.abspath(__file__))
cardcat = os.path.join(here, '..', '..', 'tools', 'cardcat.sh')
cat = lambda path: subprocess.run(['sh', cardcat, img, path], capture_output=True).stdout
reg = {p['id']: p for p in json.load(open(os.path.join(work, 'site', 'registry.json')))['plugins']}
files, dirs = {}, set()


def walk(d):
    for line in cat(d).decode('utf-8', 'replace').splitlines():
        m = re.match(r'^\s*(\S+)  (.*)$', line)
        if not m:
            continue
        size, name = m[1], m[2].rstrip('/')
        if name.startswith('._'):
            continue
        p = d.rstrip('/') + '/' + name
        if size == 'dir':
            dirs.add(p.upper())
            walk(p)
        else:
            files[p] = int(size)


walk('/')
leftovers = [p for p in files if p.upper().endswith(('.PART', '.OK', '-NEW.CVP'))]
by_id = {}
for p in sorted(files):
    if not p.upper().endswith('.CVP'):
        continue
    b = cat(p)
    ok = b[:8] == b'CVPLUG\0\0'
    t = lambda o, n: b[o:o + n].split(b'\0')[0].decode('ascii', 'replace')
    i, v = (t(52, 32), t(116, 16)) if ok else ('?', '?')
    sha = hashlib.sha256(b).hexdigest()
    rel = i in reg and sha == reg[i]['download']['sha256']
    by_id.setdefault(i, []).append((p, v, sha))
    print('  %-38s %-26s %-8s %s' % (p, i, v, 'release' if rel else ''))
print('  leftovers:', ', '.join(leftovers) or 'none')

sha_of = lambda f: hashlib.sha256(open(f, 'rb').read()).hexdigest()
bad = 0
for e in sys.argv[3:]:
    why = None
    if e == 'clean':
        why = leftovers and 'left: %s' % leftovers
    elif e == 'fw':
        why = hashlib.sha256(cat('/PARROTCART.UF2')).hexdigest() != sha_of(os.path.join(work, 'shop', 'PARROTCART.UF2')) and 'not the shop\'s'
    elif e.startswith('nofile:'):
        why = e[7:] in files and 'it is there'
    elif e.startswith('has:'):
        why = e[4:] not in files and 'it isn\'t there'
    elif e.startswith('dir:'):
        why = e[4:].upper() not in dirs and 'no folder'
    else:
        i, want = e.split('=', 1)
        have = by_id.get(i, [])
        if want.startswith(('file:', 'one:', 'any:')):
            kind, names = want.split(':', 1)
            shas = {sha_of(f) for f in names.split(',')}
            good = [h for h in have if h[2] in shas]
            if kind == 'any':
                why = not good and 'no good copy: %s' % have
            else:
                why = (len(have) != 1 or not good) and 'copies: %s' % [(h[0], h[1]) for h in have]
        else:
            why = (len(have) != 1 or have[0][1] != want or have[0][2] != reg[i]['download']['sha256']) and \
                'copies: %s' % [(h[0], h[1]) for h in have]
    if why:
        print('  FAIL %s: %s' % (e, why))
        bad += 1
print('CHECK', 'FAILED %d' % bad if bad else 'OK')
sys.exit(1 if bad else 0)
