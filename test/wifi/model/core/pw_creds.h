/* The saved network, as one small record (kept in the Pico's last flash
 * sector, or the Mac model's --creds file):
 *   0  4  "PWCR"
 *   4  1  version (1)
 *   5  1  SSID length (1..32)
 *   6 32  SSID
 *  38  1  password length (0..63)
 *  39 64  password
 * 103  2  CRC-16/CCITT-FALSE of bytes 0..102, little-endian
 */
#ifndef PW_CREDS_H
#define PW_CREDS_H

#include <stdint.h>

#define PW_CREDS_REC 105

typedef struct {
    uint8_t ssid_len;
    uint8_t ssid[32];
    uint8_t pw_len;
    uint8_t pw[64];
} pw_creds_t;

void pw_creds_pack(const pw_creds_t *c, uint8_t rec[PW_CREDS_REC]);
/* 1 if rec holds a good record (else c is zeroed) */
int pw_creds_unpack(pw_creds_t *c, const uint8_t rec[PW_CREDS_REC]);

#endif
