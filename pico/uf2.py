#!/usr/bin/env python3
"""pico/uf2.py -- the Parrot Wi-Fi firmware that travels inside UPDATES.CVP.

  uf2.py header UF2 VERSION OUT.h   checks UF2 (below) and writes the header
                                    the app is built with: the version, the
                                    block count and the SHA-256
  uf2.py check UF2 HEADER           the header is UF2's (CMake runs it when it
                                    configures: a new UF2 needs a new header)
  uf2.py append CVP UF2             UF2 at the end of CVP, at a sector's
                                    start (zeros after the README up to it)

Online Updater finds the firmware at the end of its own .CVP on the card:
it starts (file size - UF2 size), which is a whole number of sectors.
The menu, the site and the registry read a .CVP's header, image and README
by the offsets in its header, so what comes after them changes nothing.

The check: every block is a UF2 block for an RP2350 Arm Secure image
(family 0xe48bff59), numbered 0 to n-1 of n, below 0x103FF000, VERSION in
the image. The last 4 KB of the Pico 2 W's 4 MB of flash is where Parrot
Wi-Fi keeps the saved network. An absolute-family block (the Pico SDK's
RP2350-E10 workaround, at 0x10FFFF00) is refused: an A2 chip's bootrom
writes it, and on 4 MB of flash 0x10FFFF00 is that sector. Online Updater
leaves such blocks out too (src/uf2pick.h); refusing them here keeps the
UF2 safe to drag onto a Pico from a computer as well."""
import hashlib
import struct
import sys

MAGIC = (0x0A324655, 0x9E5D5157, 0x0AB16F30)
ARM_S = 0xE48BFF59                      # RP2350, Arm Secure
FLASH, KEEP = 0x10000000, 0x103FF000    # the flash; the saved network's 4 KB on a 4 MB Pico 2 W


def read_uf2(path, version):
    data = open(path, 'rb').read()
    if not data or len(data) % 512:
        sys.exit('%s: not whole 512-byte blocks' % path)
    image = {}
    n = len(data) // 512
    for k in range(n):
        b = data[512 * k:512 * (k + 1)]
        m0, m1, flags, addr, size, no, total, family = struct.unpack_from('<8I', b)
        if (m0, m1, struct.unpack_from('<I', b, 508)[0]) != MAGIC or not flags & 0x2000 or size > 476:
            sys.exit('%s: block %d is not a UF2 block for an RP2350' % (path, k))
        if family != ARM_S or flags & 1:
            sys.exit('%s: block %d is family 0x%08x at 0x%08x: only RP2350 Arm Secure blocks go to the Pico '
                     '(an RP2350-E10 absolute block erases the saved network on an A2 chip)' % (path, k, family, addr))
        if addr < FLASH or addr + size > KEEP:
            sys.exit('%s: block %d is for 0x%08x, outside 0x%08x-0x%08x (the last 4 KB keeps the saved network)'
                     % (path, k, addr, FLASH, KEEP))
        if no != k or total != n:
            sys.exit('%s: block %d says it is %d of %d: not a whole image' % (path, k, no, total))
        image[addr] = b[32:32 + size]
    flat = b''.join(image[a] for a in sorted(image))
    if version is not None and (version.encode() + b'\0') not in flat:
        sys.exit('%s: version %s is not in its image' % (path, version))
    return data


def header(data, version):
    sha = hashlib.sha256(data).digest()
    return ('// src/firmware.h -- made by pico/uf2.py from pico/PARROTWIFI.UF2: don\'t edit.\n'
            '// The Parrot Wi-Fi firmware at the end of UPDATES.CVP (pico/uf2.py says how).\n'
            '#pragma once\n'
            '#define PW_UF2_VERSION "%s"\n'
            '#define PW_UF2_BLOCKS %du\n'
            '#define PW_UF2_SIZE (PW_UF2_BLOCKS * 512u)\n'
            '#define PW_UF2_SHA256 {%s}\n' % (version, len(data) // 512, ', '.join('0x%02x' % c for c in sha)))


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'header' and len(sys.argv) == 5:
        data = read_uf2(sys.argv[2], sys.argv[3])
        open(sys.argv[4], 'w').write(header(data, sys.argv[3]))
    elif cmd == 'check' and len(sys.argv) == 4:
        text = open(sys.argv[3]).read()
        version = text.split('#define PW_UF2_VERSION "')[1].split('"')[0]
        if header(read_uf2(sys.argv[2], version), version) != text:
            sys.exit('%s is not %s\'s: python3 pico/uf2.py header %s %s %s' % (sys.argv[3], sys.argv[2], sys.argv[2], version, sys.argv[3]))
    elif cmd == 'append' and len(sys.argv) == 4:
        uf2 = read_uf2(sys.argv[3], None)
        cvp = open(sys.argv[2], 'rb').read()
        if cvp[:8] != b'CVPLUG\0\0':
            sys.exit('%s is not a plugin' % sys.argv[2])
        if cvp.endswith(uf2):
            return
        cvp += b'\0' * (-len(cvp) % 512) + uf2
        open(sys.argv[2], 'wb').write(cvp)
    else:
        sys.exit(__doc__)


main()
