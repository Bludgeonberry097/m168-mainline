#!/usr/bin/env python3
# boot.img v2: адреса и версии берём из заголовка рабочего boot.img (header.bin).
# dtb в образе стоковый: на него U-Boot накладывает dtbo, ядро его не видит.
import gzip, hashlib, struct, sys, tarfile

kernel = open('shim.bin', 'rb').read() + open(sys.argv[1], 'rb').read()
ramdisk = gzip.compress(b'070701' + b'0' * 40 + b'00000001' + b'0' * 40 +
                        b'0000000B' + b'0' * 8 + b'TRAILER!!!\0\0\0\0', mtime=0)
dtb = open('stock.dtb', 'rb').read()
h = bytearray(open('header.bin', 'rb').read())
P = struct.unpack_from('<I', h, 36)[0]
assert h[:8] == b'ANDROID!' and struct.unpack_from('<I', h, 40)[0] == 2 and P == len(h)
struct.pack_into('<I', h, 8, len(kernel))
struct.pack_into('<I', h, 16, len(ramdisk))
struct.pack_into('<I', h, 24, 0)            # second
struct.pack_into('<IQ', h, 1632, 0, 0)      # recovery_dtbo
struct.pack_into('<I', h, 1648, len(dtb))
sha = hashlib.sha1()
for part in (kernel, ramdisk, b'', b'', dtb):
    sha.update(part)
    sha.update(struct.pack('<I', len(part)))
h[576:608] = sha.digest().ljust(32, b'\0')
pad = lambda b: b + b'\0' * (-len(b) % P)
img = bytes(h) + pad(kernel) + pad(ramdisk) + pad(dtb) + b'SEANDROIDENFORCE'
print('boot.img:', len(img))
assert len(img) <= 64 * 1024 * 1024, 'не влезает в раздел boot'
open('boot.img', 'wb').write(img)
with tarfile.open('boot-mainline-odin.tar', 'w', format=tarfile.USTAR_FORMAT) as t:
    t.add('boot.img')
