#include "pw_capport.h"
#include <stdio.h>
#include <string.h>

/* DNS (RFC 1035): a 12-byte header, then the question: the name as labels
 * (a length byte, at most 63, then the label; a 0 ends it), its type and
 * its class. */
#define DNS_QR      0x8000
#define DNS_AA      0x0400
#define DNS_RD      0x0100
#define DNS_RA      0x0080
#define RC_FORMERR  1
#define RC_NOTIMP   4
#define T_A         1
#define T_ANY       255
#define C_IN        1
#define C_ANY       255

int pw_dns_reply(const uint8_t *q, int qlen, uint8_t *out, int outmax, const uint8_t ip[4])
{
    if (qlen < 12 || outmax < 12)
        return 0;
    unsigned flags = (unsigned)q[2] << 8 | q[3];
    if (flags & DNS_QR)
        return 0;                               /* an answer, not a question */
    unsigned opcode = (flags >> 11) & 15;
    unsigned qd = (unsigned)q[4] << 8 | q[5];
    unsigned rcode = 0, an = 0;
    int n = 12;                                 /* the header; the rest after it */
    int qend = 0, qtype = 0, qclass = 0;

    if (opcode != 0) {
        rcode = RC_NOTIMP;                      /* only standard queries */
    } else if (qd < 1) {
        rcode = RC_FORMERR;
    } else {
        int i = 12;
        while (i < qlen && q[i] != 0) {
            if (q[i] > 63) {                    /* (a pointer: not in a question) */
                i = qlen;
                break;
            }
            i += 1 + q[i];
        }
        if (i + 5 > qlen || i + 1 - 12 > 255) {
            rcode = RC_FORMERR;
        } else {
            qtype = q[i + 1] << 8 | q[i + 2];
            qclass = q[i + 3] << 8 | q[i + 4];
            qend = i + 5;
        }
    }
    /* the answer: the header first (the id and RD as asked), then the
     * question, then an A record if one was asked for */
    int answer = !rcode && (qtype == T_A || qtype == T_ANY) && (qclass == C_IN || qclass == C_ANY);
    if (!rcode && qend + (answer ? 16 : 0) > outmax)
        rcode = RC_FORMERR;                     /* (no room: a name that long isn't asked) */
    if (!rcode) {
        memmove(out + 12, q + 12, (size_t)(qend - 12));
        n = qend;
        if (answer) {
            uint8_t *a = out + n;
            a[0] = 0xC0;                        /* the name: the question's, at 12 */
            a[1] = 12;
            a[2] = 0;
            a[3] = T_A;
            a[4] = 0;
            a[5] = C_IN;
            a[6] = (uint8_t)(PW_DNS_TTL >> 24);
            a[7] = (uint8_t)(PW_DNS_TTL >> 16);
            a[8] = (uint8_t)(PW_DNS_TTL >> 8);
            a[9] = (uint8_t)PW_DNS_TTL;
            a[10] = 0;
            a[11] = 4;
            memcpy(a + 12, ip, 4);
            n += 16;
            an = 1;
        }
    }
    unsigned f = DNS_QR | opcode << 11 | DNS_AA | (flags & DNS_RD) | DNS_RA | rcode;
    if (out != q)
        memcpy(out, q, 2);                      /* the id */
    out[2] = (uint8_t)(f >> 8);
    out[3] = (uint8_t)f;
    out[4] = 0;
    out[5] = rcode ? 0 : 1;                     /* the question, back */
    out[6] = 0;
    out[7] = (uint8_t)an;
    memset(out + 8, 0, 4);                      /* no authority, no additional */
    return n;
}

int pw_portal_uri(char *out, int max, const uint8_t ip[4])
{
    int n = snprintf(out, (size_t)max, "http://%u.%u.%u.%u/", ip[0], ip[1], ip[2], ip[3]);
    return n < 0 || n >= max ? -1 : n;
}
