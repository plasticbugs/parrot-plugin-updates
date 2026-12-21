"""test/e2e/probe.py PORT LOG -- an iPhone that joined the Wi-Fi adapter's
setup network from its camera: iOS checks for a captive portal
(captive.apple.com, then the page the redirect names) but opens no page.
The adapter's model serves setup's page on 127.0.0.1:PORT (--setup-port).
Each step a line in LOG. Gives up after 30 s."""
import http.client, sys, time

port, log_path = int(sys.argv[1]), sys.argv[2]
UA = 'CaptiveNetworkSupport-481.0.1 wispr'
log = open(log_path, 'a')


def get(host, path):
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
    c.request('GET', path, headers={'Host': host, 'User-Agent': UA})
    r = c.getresponse()
    r.read()
    c.close()
    return r.status, r.getheader('Location') or ''


end = time.time() + 30
while time.time() < end:
    try:
        st, loc = get('captive.apple.com', '/hotspot-detect.html')
        log.write('check %d %s\n' % (st, loc))
        if st == 302:
            st, _ = get('127.0.0.1:%d' % port, '/')
            log.write('its look at the page %d\n' % st)
            sys.exit(0 if st == 200 else 1)
    except OSError:
        pass
    time.sleep(0.2)
log.write('no setup network\n')
sys.exit(1)
