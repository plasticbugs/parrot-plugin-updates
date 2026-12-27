#!/usr/bin/env python3
"""Transmit Files' page: page/send.html with page/send.css, page/send.js and page/sd.js in
it, as core/pw_page.c, which the adapter serves. The parrot is drawn here
from the same 16x16 picture as the TV's.

    tools/mkpage.py            writes core/pw_page.c
    tools/mkpage.py --check    says whether it is up to date
    tools/mkpage.py --html F   the page alone, to look at
"""
import base64
import hashlib
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
PARROT = """
................
................
........88......
.....8888.......
...88888888.....
..88888888......
.E88FFF888......
EEEFF.FF88......
EEE.FFF8888.....
EE...F88888.....
.E..8888888.....
....888888A.....
...888888AA4....
...8888AA444....
...888AA444.....
...88AA44.......
""".split()
INK = {'8': '#e8584f', 'E': '#ccc', 'F': '#fff', 'A': '#e6cf5a', '4': '#5c5cf0'}


def read(name):
    with open(os.path.join(ROOT, 'page', name), encoding='utf-8') as f:
        return f.read()


def parrot():
    paths = {}
    for y, row in enumerate(PARROT):
        for m in re.finditer(r'([^.])\1*', row):
            paths.setdefault(m[1], []).append('M%d %dh%dv1h-%dz' % (m.start(), y, len(m[0]), len(m[0])))
    return '<svg viewBox="0 1 12 15" aria-hidden="true" shape-rendering="crispEdges">' + \
        ''.join('<path fill="%s" d="%s"/>' % (INK[k], ''.join(v)) for k, v in paths.items()) + '</svg>'


def squeeze(js):
    """Whole-line comments and indents only: nothing that could change what it does."""
    out = []
    for line in js.split('\n'):
        t = line.strip()
        if t and not t.startswith('//'):
            out.append(re.sub(r'\s{2,}// .*$', '', t))
    return '\n'.join(out)


def page():
    css = ''.join(x.strip() for x in read('send.css').split('\n'))
    js = squeeze(read('send.js') + read('sd.js'))
    html = '\n'.join(x for x in read('send.html').split('\n') if x)
    html = html.replace('<!--PARROT-->', parrot()).replace('/*CSS*/', css).replace('/*JS*/', js)
    sha = lambda s: "'sha256-%s'" % base64.b64encode(hashlib.sha256(s.encode()).digest()).decode()
    csp = ("default-src 'none'; style-src %s; script-src %s; connect-src 'self'; img-src data:; "
           "base-uri 'none'; form-action 'none'; frame-ancestors 'none'") % (sha(css), sha(js))
    return html.encode(), csp


def c_file(html, csp):
    lines = ['/* Made by tools/mkpage.py from page/. Don\'t edit it here. */', '#include "pw.h"', '#include "pw_int.h"', '',
             'const uint32_t pw_page_len = %du;' % len(html),
             'const char pw_page_csp[] =\n    "%s";' % csp, 'const char pw_page[] = {']
    for i in range(0, len(html), 24):
        lines.append('    ' + ','.join(str(b if b < 128 else b - 256) for b in html[i:i + 24]) + ',')
    return '\n'.join(lines + ['    0', '};', ''])


def main():
    html, csp = page()
    if len(sys.argv) > 2 and sys.argv[1] == '--html':
        open(sys.argv[2], 'wb').write(html)
        return 0
    out = os.path.join(ROOT, 'core', 'pw_page.c')
    text = c_file(html, csp)
    if len(sys.argv) > 1 and sys.argv[1] == '--check':
        same = os.path.exists(out) and open(out).read() == text
        print('the page is up to date' if same else 'core/pw_page.c is old: run tools/mkpage.py')
        return 0 if same else 1
    open(out, 'w').write(text)
    print('core/pw_page.c: %d bytes of page' % len(html))
    return 0


sys.exit(main())
