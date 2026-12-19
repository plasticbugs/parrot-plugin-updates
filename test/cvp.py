"""test/cvp.py OUT ID NAME VERSION IMAGE_BYTES [MARK FILE] -- a plugin file for
the tests: the .CVP's 512-byte header and IMAGE_BYTES of random bytes (the
same for the same arguments). With MARK and FILE, also the mark Updates
writes beside a checked download (src/card.c's card_mark) for that file."""
import hashlib, random, sys

out, pid, name, version, n = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], int(sys.argv[5])
image = bytes(random.Random(pid).getrandbits(8) for _ in range(n))
h = bytearray(512)
h[0:8] = b'CVPLUG\0\0'
h[8:12] = (512).to_bytes(4, 'little')
h[12:16] = (1).to_bytes(4, 'little')
h[16:20] = len(image).to_bytes(4, 'little')
h[20:52] = hashlib.sha256(image).digest()
for off, size, text in ((52, 32, pid), (84, 32, name), (116, 16, version), (132, 32, 'Parrot Cart tests')):
    h[off:off + size] = text.encode().ljust(size, b'\0')
data = bytes(h) + image
open(out, 'wb').write(data)
if len(sys.argv) > 7:
    mark = 'parrot-update 1\nsize %d\nsha256 %s\nfile %s\n' % (len(data), hashlib.sha256(data).hexdigest(), sys.argv[7])
    open(sys.argv[6], 'wb').write(mark.encode().ljust(512, b'\0'))
