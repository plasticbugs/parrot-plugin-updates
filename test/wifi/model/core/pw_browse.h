/* Printers on the home network, by multicast DNS (RFC 6762) and DNS-SD (RFC
 * 6763): what is announced as _ipp._tcp or _ipps._tcp and takes image/urf, as
 * every AirPrint printer does. PROTOCOL.md "Print". */
#ifndef PW_BROWSE_H
#define PW_BROWSE_H

#include <stdint.h>

#define PW_PRINTERS   12        /* remembered at once */
#define PW_PNAME_MAX  63        /* a service's name: UTF-8, no 0 inside */

enum { PW_PP_IPP = 1, PW_PP_IPPS = 2 };     /* how it can be reached */

typedef struct {
    char name[PW_PNAME_MAX + 1];
    uint8_t ip[4];
    uint16_t port[2];           /* ipp, ipps; 0: not that way */
    char path[2][64];           /* "ipp/print", without its first / */
    char host[64];              /* "HP1234.local" */
} pw_printer_t;

/* Look for printers: told() has each one's name once (again with ways that
 * weren't known), from pw_browse_poll(). 0, or -1 with no multicast. */
int  pw_browse_find(void (*told)(const char *name, uint8_t ways), uint32_t now);
void pw_browse_find_stop(void);
int  pw_browse_finding(void);
/* Ask for one by its name: then pw_browse_got() says 1 (*p has it), 0 (not
 * yet) or -1 (nobody has it). fresh: 1 to ask again even if it's known. */
int  pw_browse_ask(const char *name, int fresh, uint32_t now);
int  pw_browse_got(pw_printer_t *p, uint32_t now);
void pw_browse_ask_stop(void);
void pw_browse_poll(uint32_t now);
void pw_browse_off(void);       /* all of it, and what was found forgotten */

#endif
