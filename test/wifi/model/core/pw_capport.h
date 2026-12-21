/* Setup mode's DNS and DHCP answers, the ones that tell a phone at once
 * that it is on a captive portal (the setup page). Plain functions on
 * bytes: the Pico's dnsserver and dhcpserver call them (pico/third_party),
 * and so do the tests.
 *
 * DNS: every name is the adapter. An A question gets its address; every
 * other record type (AAAA, HTTPS, SVCB...) gets an empty answer, NOERROR,
 * straight away, so that a phone never waits for one.
 *
 * DHCP: the router and the DNS server are the adapter (dhcpserver.c), and
 * option 114 (RFC 8910) names the setup page. RFC 8908 has phones use it
 * only for an https address with a trusted certificate, which a setup
 * network can't have (Android checks; iOS 27 with an http page there
 * still shows its sign-in sheet at once), so phones find the page with
 * their usual checks, which pw_setup.c's web server answers. */
#ifndef PW_CAPPORT_H
#define PW_CAPPORT_H

#include <stdint.h>

#define PW_DNS_TTL          60      /* seconds */
#define PW_DHCP_OPT_PORTAL  114     /* RFC 8910: the captive portal's address */

/* The answer to the DNS message q (qlen bytes), made in out (outmax bytes;
 * out may be q), with ip the adapter's address: its length, or 0 for no
 * answer (q is an answer itself, or shorter than a header). */
int pw_dns_reply(const uint8_t *q, int qlen, uint8_t *out, int outmax, const uint8_t ip[4]);

/* Option 114's text for the adapter at ip ("http://192.168.4.1/") in out:
 * its length (no NUL in the option), or -1 if it doesn't fit. */
int pw_portal_uri(char *out, int max, const uint8_t ip[4]);

#endif
