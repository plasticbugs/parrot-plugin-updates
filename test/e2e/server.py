"""A local stand-in for the plugins site, GitHub's release downloads and the shop's
firmware file, for the Updates tests. python3 server.py SITE_DIR PORT FAULTS.json LOG
  /site/PATH                       SITE_DIR/PATH (the plugins site)
  /gh/OWNER/REPO/releases/download/TAG/NAME   302 to /objects/... as GitHub does
  /objects/...                     the release's file (the site's copy of it)
  /shop/firmware/PARROTCART.UF2    SITE_DIR/../shop/PARROTCART.UF2
FAULTS maps a path to "cut" (half the body, then the connection closes) or "bad"
(a byte changed). It's read again on each request, so a test can change it."""
import http.server, json, os, sys, threading, urllib.parse

site, port, faults_path, log_path = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
reg = json.load(open(os.path.join(site, 'registry.json')))
by_from = {}
for p in reg['plugins']:
    u = urllib.parse.urlparse(p['download']['from'])
    by_from[u.path] = os.path.join(site, 'plugins', p['id'], p['download']['name'])
lock = threading.Lock()

def log(s):
    with lock, open(log_path, 'a') as f:
        f.write(s + '\n')

class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass
    def send_file(self, path, fault):
        data = open(path, 'rb').read()
        if fault == 'bad':
            data = bytearray(data); data[len(data) // 2] ^= 0x55; data = bytes(data)
        self.send_response(200)
        self.send_header('Content-Length', str(len(data)))
        self.send_header('Content-Type', 'application/octet-stream')
        self.end_headers()
        if fault == 'cut':
            self.wfile.write(data[:len(data) // 2]); self.wfile.flush()
            self.close_connection = True
            return 'cut at %d of %d' % (len(data) // 2, len(data))
        self.wfile.write(data)
        return 'sent %d%s' % (len(data), ' (a byte changed)' if fault == 'bad' else '')
    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        try:
            faults = json.load(open(faults_path)) if os.path.exists(faults_path) else {}
        except ValueError:
            faults = {}
        fault = faults.get(path)
        if path.startswith('/gh/'):
            gh = path[3:]
            if gh in by_from:
                to = '/objects' + gh       # (as GitHub does: to its asset host, which the model maps here)
                self.send_response(302); self.send_header('Location', 'https://release-assets.githubusercontent.com' + to + '?sp=r&sig=test')
                self.send_header('Content-Length', '0'); self.end_headers()
                log('GET %s -> 302 %s' % (path, to)); return
        elif path.startswith('/objects/') and path[8:] in by_from:
            log('GET %s %s' % (path, self.send_file(by_from[path[8:]], fault))); return
        elif path.startswith('/site/'):
            f = os.path.normpath(os.path.join(site, path[6:]))
            if f.startswith(os.path.abspath(site)) and os.path.isfile(f):
                log('GET %s %s' % (path, self.send_file(f, fault))); return
        elif path == '/shop/firmware/PARROTCART.UF2':
            f = os.path.join(os.path.dirname(os.path.abspath(site)), 'shop', 'PARROTCART.UF2')
            log('GET %s %s' % (path, self.send_file(f, fault))); return
        self.send_response(404); self.send_header('Content-Length', '0'); self.end_headers()
        log('GET %s 404' % path)

http.server.ThreadingHTTPServer(('127.0.0.1', port), H).serve_forever()
