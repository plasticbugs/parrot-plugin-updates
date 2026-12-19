#include "pw_creds.h"
#include "pw_frame.h"
#include <string.h>

void pw_creds_pack(const pw_creds_t *c, uint8_t rec[PW_CREDS_REC])
{
    memset(rec, 0, PW_CREDS_REC);
    memcpy(rec, "PWCR", 4);
    rec[4] = 1;
    rec[5] = c->ssid_len;
    memcpy(rec + 6, c->ssid, c->ssid_len > 32 ? 32 : c->ssid_len);
    rec[38] = c->pw_len;
    memcpy(rec + 39, c->pw, c->pw_len > 63 ? 63 : c->pw_len);
    uint16_t crc = pw_crc16(0xFFFF, rec, 103);
    rec[103] = (uint8_t)crc;
    rec[104] = (uint8_t)(crc >> 8);
}

int pw_creds_unpack(pw_creds_t *c, const uint8_t rec[PW_CREDS_REC])
{
    memset(c, 0, sizeof *c);
    if (memcmp(rec, "PWCR", 4) != 0 || rec[4] != 1)
        return 0;
    uint16_t crc = pw_crc16(0xFFFF, rec, 103);
    if (rec[103] != (uint8_t)crc || rec[104] != (uint8_t)(crc >> 8))
        return 0;
    if (rec[5] == 0 || rec[5] > 32 || rec[38] > 63)
        return 0;
    c->ssid_len = rec[5];
    memcpy(c->ssid, rec + 6, c->ssid_len);
    c->pw_len = rec[38];
    memcpy(c->pw, rec + 39, c->pw_len);
    return 1;
}
