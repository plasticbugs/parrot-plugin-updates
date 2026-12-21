"""test/e2e/phone.py PORT SSID PASSWORD LOG -- a phone on the Wi-Fi adapter's
setup network: the adapter's model serves setup's page on 127.0.0.1:PORT
while setup runs (--setup-port). It waits for the page, picks SSID from its
list, sends PASSWORD (the model's pretend network's), and follows the
page to its status, each step a line in LOG. Gives up after 60 s."""
import http.client, re, sys, time, urllib.parse

port, ssid, password, log_path = int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4]
log = open(log_path, 'a')


def say(s):
    log.write(s + '\n')
    log.flush()


def get(path, body=None):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
    if body is None:
        c.request('GET', path)
    else:
        c.request('POST', path, body=body, headers={'Content-Type': 'application/x-www-form-urlencoded'})
    r = c.getresponse()
    data = r.read().decode('utf-8', 'replace')
    c.close()
    return r.status, r.getheader('Location') or '', data


end = time.time() + 60
page = None
while time.time() < end:
    try:
        st, loc, page = get('/')
        say('GET / %d' % st)
        if st == 200 and 'name="n"' in page:
            break
    except OSError:
        pass
    page = None
    time.sleep(0.2)
if page is None:
    say('no setup page')
    sys.exit(1)
n = None
for value, name in re.findall(r'name="n" value="(\d+)"[^>]*> ([^<]*)', page):
    if name.strip() == ssid:
        n = value
if n is None:
    say('%s is not in the list' % ssid)
    sys.exit(1)
st, loc, _ = get('/join', urllib.parse.urlencode({'n': n, 'name': '', 'pw': password}))
say('POST /join %d %s' % (st, loc))
for _ in range(30):
    time.sleep(0.5)
    try:
        st, loc, body = get('/status')
    except OSError:
        say('the setup network went')
        break
    text = re.sub(r'<[^>]*>', ' ', re.sub(r'(?s)<(style|script)\b.*?</\1>', ' ', body))
    say('GET /status %d %s' % (st, ' '.join(text.split())[:120]))
    if 'online' in text.lower() or st != 200:
        break
