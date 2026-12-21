// qr.h -- a QR code, for the Wi-Fi setup screen: a phone's camera reads
// "WIFI:T:WPA;S:<network>;P:<password>;;" from it and joins the network.
// Byte mode, error correction level M, versions 1 to 6 (up to 106 bytes),
// the mask chosen by the standard's penalty rules (ISO/IEC 18004).
// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define QR_MAX 41                       // version 6: 41 x 41 modules

typedef struct {
    uint8_t size;                       // modules a side (21 to 41), 0: none
    uint8_t m[QR_MAX * QR_MAX];         // bit 0: dark (the rest: qr.c's own)
} qr_t;

// Make the code for n bytes of s: false if they don't fit in version 6.
bool qr_make(qr_t *q, const uint8_t *s, int n);

static inline bool qr_dark(const qr_t *q, int x, int y) { return q->m[y * QR_MAX + x] & 1; }

// The Wi-Fi network's text for a phone: "WIFI:T:WPA;S:name;P:password;;",
// with \ ; , : and " escaped. Its length, or -1 if it doesn't fit in max.
int qr_wifi_text(char *out, int max, const char *ssid, const char *password);
