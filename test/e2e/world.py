"""test/e2e/world.py WORK UPDATES_CVP: setup.sh's second half. Adds Online Updater 0.2.2
(made by setup.sh, tagged online), a tiny test plugin, an online test plugin and
firmware 1.21 to the site copy in WORK/site, writes WORK/shop/PARROTCART.UF2 and
WORK/faults.json, and fills the card folders WORK/cards/A, B, C, T, P, D and O
from the site's own plugin files."""
import hashlib, json, os, random, sys

E, updates_cvp = sys.argv[1], sys.argv[2]
site = os.path.join(E, 'site')
reg_path = os.path.join(site, 'registry.json')
reg = json.load(open(reg_path))
by_id = {p['id']: p for p in reg['plugins']}
rnd = random.Random(121)


def site_file(pid):
    p = by_id[pid]
    return open(os.path.join(site, 'plugins', pid, p['download']['name']), 'rb').read()


def field(b, name, value):
    off, n = {'id': (52, 32), 'version': (116, 16)}[name]
    b = bytearray(b)
    b[off:off + n] = value.encode().ljust(n, b'\0')
    return bytes(b)


def older(v):
    n = [int(x) for x in v.split('.')[:3]] + [0, 0]
    n = n[:3]
    for k in (2, 1, 0):
        if n[k] > 0:
            n[k] -= 1
            return '%d.%d.%d' % tuple(n)
    return '0.0.0'


def newer(v):
    n = ([int(x) for x in v.split('.')[:3]] + [0, 0])[:3]
    n[2] += 1
    return '%d.%d.%d' % tuple(n)


def cvp(pid, name, version, image):
    """a plugin file of our own: a 512-byte header (card.js's layout) and the image"""
    h = bytearray(512)
    h[0:8] = b'CVPLUG\0\0'
    h[8:12] = (512).to_bytes(4, 'little')
    h[12:16] = (1).to_bytes(4, 'little')
    h[16:20] = len(image).to_bytes(4, 'little')
    h[20:52] = hashlib.sha256(image).digest()
    for off, n, s in ((52, 32, pid), (84, 32, name), (116, 16, version), (132, 32, 'Parrot Cart tests')):
        h[off:off + n] = s.encode().ljust(n, b'\0')
    return bytes(h) + image


def add(entry, data, gh_repo):
    pid, fname = entry['id'], entry['download']['name']
    d = os.path.join(site, 'plugins', pid)
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, fname), 'wb').write(data)
    hdr = int.from_bytes(data[8:12], 'little')
    entry['download'].update(
        url='https://plasticbugs.github.io/parrot-cart-plugins/plugins/%s/%s' % (pid, fname),
        size=len(data), sha256=hashlib.sha256(data).hexdigest(),
        **{'from': 'https://github.com/%s/releases/download/v%s/%s' % (gh_repo, entry['version'], fname)})
    entry['image'] = {'size': len(data) - hdr, 'sha256': data[20:52].hex()}
    reg['plugins'].append(entry)
    by_id[pid] = entry


# ---- the site ----------------------------------------------------------------------
upd = open(os.path.join(site, 'plugins', 'parrotcart.updates', 'UPDATES.CVP'), 'rb').read()
add({'id': 'parrotcart.updates', 'name': 'Online Updater', 'version': '0.2.2', 'tags': ['online'],
     'download': {'name': 'UPDATES.CVP'},
     'notes': "## What's new\n\n- **Faster** card checks, and the `Wi-Fi` list [sorted](https://example.invalid).\n\n"
              'Source: https://github.com/plasticbugs/parrot-plugin-updates/tree/v0.2.2'},
    upd, 'plasticbugs/parrot-plugin-updates')
tiny_image = bytes(rnd.getrandbits(8) for _ in range(12000))
add({'id': 'test.tiny', 'name': 'Tiny', 'version': '0.1.1', 'tags': [], 'download': {'name': 'TINY.CVP'},
     'notes': 'A test plugin.'},
    cvp('test.tiny', 'Tiny', '0.1.1', tiny_image), 'test/parrot-plugin-tiny')
# an online plugin, not on any card: online plugins have no folder of their own,
# so a new one goes in /PLUGINS
add({'id': 'test.lobby', 'name': 'Lobby Test', 'version': '0.1.0', 'tags': ['games', 'online'],
     'download': {'name': 'LOBBY.CVP'}, 'notes': 'A test plugin.'},
    cvp('test.lobby', 'Lobby Test', '0.1.0', bytes(rnd.getrandbits(8) for _ in range(7000))), 'test/parrot-plugin-lobby')
json.dump(reg, open(reg_path, 'w'))

uf2 = bytes(rnd.getrandbits(8) for _ in range(512 * 300))
open(os.path.join(E, 'shop', 'PARROTCART.UF2'), 'wb').write(uf2)
fw_path = os.path.join(site, 'firmware.json')
fw = json.load(open(fw_path)) if os.path.exists(fw_path) else {
    'format': 1, 'url': 'https://parrotcart.com/firmware/PARROTCART.UF2', 'support': 'https://parrotcart.com/support/#firmware'}
fw.update(version='1.21', size=len(uf2), sha256=hashlib.sha256(uf2).hexdigest())
json.dump(fw, open(fw_path, 'w'), indent=2)


def site_path(pid):
    return '/site/plugins/%s/%s' % (pid, by_id[pid]['download']['name'])


def gh_path(pid):
    return '/objects' + by_id[pid]['download']['from'][len('https://github.com'):]


# the site's NES is cut off halfway (GitHub's is good); both PC Engines have a byte changed
json.dump({site_path('parrotcart.nes'): 'cut', site_path('parrotcart.pce'): 'bad', gh_path('parrotcart.pce'): 'bad'},
          open(os.path.join(E, 'faults.json'), 'w'), indent=1)


# ---- the cards ---------------------------------------------------------------------
def put(card, path, data):
    f = os.path.join(E, 'cards', card, path)
    os.makedirs(os.path.dirname(f), exist_ok=True)
    open(f, 'wb').write(data)


def old(pid):
    return field(site_file(pid), 'version', older(by_id[pid]['version']))


put('A', 'PLUGINS/CART.TXT', b'parrotcart 1\nfirmware 1.20\ncommit 50e3f90\ncolecovision 1.0.4\nmovies 1.1.7\n')
put('A', 'PLUGINS/UPDATES.CVP', open(updates_cvp, 'rb').read())                  # 0.1.0: updates itself
put('A', 'PLUGINS/SYSTEMS/SMS.CVP', old('parrotcart.mastersystem'))
put('A', 'PLUGINS/SYSTEMS/NES.CVP', old('parrotcart.nes'))                        # the site's copy cut off
put('A', 'PLUGINS/SYSTEMS/PCE.CVP', old('parrotcart.pce'))                        # both copies wrong
put('A', 'PLUGINS/SYSTEMS/A7800.CVP', site_file('parrotcart.atari7800'))          # twice
put('A', 'PLUGINS/OLD/A7800.CVP', old('parrotcart.atari7800'))
put('A', 'PLUGINS/ARCADE/ZAXXON.CVP', old('parrotcart.zaxxon'))
put('A', 'PLUGINS/LUA.CVP', old('parrotcart.lua'))
put('A', 'PLUGINS/MAPPY.CVP', old('parrotcart.mappy'))
put('A', 'PLUGINS/TEXTEDIT.CVP', site_file('parrotcart.texteditor'))             # up to date
d = bytearray(site_file('parrotcart.dlair'))                                      # a test build of the same version:
d[-100] ^= 1                                                                      # another image, and its SHA-256
d[20:52] = hashlib.sha256(d[int.from_bytes(d[8:12], 'little'):]).digest()         # in the header
put('A', 'PLUGINS/ARCADE/DLAIR.CVP', bytes(d))
put('A', 'PLUGINS/Test builds/PSGTRACK.CVP',                                      # newer than the site's
    field(site_file('parrotcart.psgtracker'), 'version', newer(by_id['parrotcart.psgtracker']['version'])))
put('A', 'PLUGINS/Test builds/MINE.CVP', field(site_file('parrotcart.nesinfo'), 'id', 'test.mine'))   # not on the site
put('A', 'PLUGINS/ARCADE/DKONG.CVP', site_file('parrotcart.dkong')[:50000])        # cut short
put('A', 'PLUGINS/NOTES.CVP', b'Notes, not a plugin.\n' * 20)                       # not a plugin
put('A', 'PLUGINS/BADID.CVP', field(site_file('parrotcart.psgsynth'), 'id', 'Bad ID'))   # a bad ID
put('A', 'PLUGINS/._SMS.CVP', b'junk')                                             # macOS's: skipped

put('B', 'PLUGINS/SYSTEMS/SMS.CVP', old('parrotcart.mastersystem'))
put('C', 'PLUGINS/SMS.CVP', old('parrotcart.mastersystem'))
# the Wi-Fi adapter's tests: Online Updater alone, its Wi-Fi firmware at the
# end of its file (pico/uf2.py); on D with a byte of that firmware changed
built = open(updates_cvp, 'rb').read()
put('P', 'PLUGINS/CART.TXT', b'parrotcart 1\nfirmware 1.21\n')
put('P', 'PLUGINS/MINE/UPDATES.CVP', built)                                     # (it finds itself in a folder too)
bad = bytearray(built)
bad[-5000] ^= 0x40                                                                # (in a block's data)
put('D', 'PLUGINS/CART.TXT', b'parrotcart 1\nfirmware 1.21\n')
put('D', 'PLUGINS/UPDATES.CVP', bytes(bad))

# Online Updater (tagged online) in /PLUGINS, Tiny in a folder of the owner's: both stay
put('O', 'PLUGINS/CART.TXT', b'parrotcart 1\nfirmware 1.21\n')
put('O', 'PLUGINS/UPDATES.CVP', field(site_file('parrotcart.updates'), 'version', '0.2.1'))
put('O', 'PLUGINS/MINE/TINY.CVP', cvp('test.tiny', 'Tiny', '0.1.0', tiny_image[:9000]))

put('T', 'PLUGINS/CART.TXT', b'parrotcart 1\nfirmware 1.21\n')                   # the newest: no firmware line
put('T', 'PLUGINS/TINY.CVP', cvp('test.tiny', 'Tiny', '0.1.0', tiny_image[:9000]))
