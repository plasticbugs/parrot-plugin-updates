/* A small mDNS responder (RFC 6762) for one name, "parrot.local", while
 * Transmit Files' page is on: PROTOCOL.md "Send". It answers for its address
 * (A) and nothing else. If another machine has the name it takes
 * "parrot-xxxx.local" instead, from the board's own number. */
#ifndef PW_MDNS_H
#define PW_MDNS_H

#include <stdint.h>

void pw_mdns_start(const uint8_t ip[4], uint32_t now);
void pw_mdns_poll(uint32_t now);
void pw_mdns_stop(void);            /* says goodbye */
/* "parrot.local" once it's ours, "" before that (or with no multicast) */
const char *pw_mdns_name(void);

#endif
