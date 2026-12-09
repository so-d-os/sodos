#!/usr/bin/env python3
"""mapa.py - mapa SODOSMAP1 de um arquivo do ext4, para o LLAMA64 ler do SSD.

    mapa.py ARQUIVO SAIDA [disco] [setor_inicial_da_particao]

Roda no Linux da VM. O mapa lista os setores do arquivo no SSD (FIEMAP) e
alguns CRCs de conferencia. Se o arquivo for copiado, movido de particao ou
baixado de novo, gere o mapa outra vez: com o mapa velho o LLAMA64 se recusa.
Padroes deste PC: disco 1 (SPCC) e setor 565743616 (particao 4); confira com
GPTLS 1.
"""
import fcntl
import os
import random
import struct
import sys
import zlib

if len(sys.argv) < 3:
    sys.exit(__doc__)
src, out = sys.argv[1:3]
disk = int(sys.argv[3]) if len(sys.argv) > 3 else 1
start = int(sys.argv[4]) if len(sys.argv) > 4 else 565743616
FIEMAP, N, UNSAFE = 0xC020660B, 1024, 0x2 | 0x4 | 0x8 | 0x80 | 0x100 | 0x200 | 0x400 | 0x800

fd = os.open(src, os.O_RDONLY)
os.fsync(fd)
size = os.fstat(fd).st_size
exts, pos = [], 0
while pos < size:
    b = bytearray(struct.pack("=QQIIII", pos, size - pos, 1, 0, N, 0) + bytes(56 * N))
    fcntl.ioctl(fd, FIEMAP, b)
    n = struct.unpack_from("=I", b, 20)[0]
    if not n:
        sys.exit("mapa.py: buraco no arquivo em %d" % pos)
    for i in range(n):
        log, phy, ln = struct.unpack_from("=QQQ", b, 32 + 56 * i)
        flags = struct.unpack_from("=I", b, 32 + 56 * i + 40)[0]
        if flags & UNSAFE or phy % 512 or log % 512:
            sys.exit("mapa.py: trecho sem setor fixo (flags %#x) em %d" % (flags, log))
        if log > pos:
            sys.exit("mapa.py: buraco no arquivo em %d" % pos)
        lba = start + phy // 512
        if exts and exts[-1][0] + exts[-1][2] == log and exts[-1][1] + exts[-1][2] // 512 == lba:
            exts[-1][2] += ln
        else:
            exts.append([log, lba, ln])
        pos = log + ln
rnd = random.Random(1)
offs = [0] + sorted(rnd.randrange(0, (size - 4096) // 4096) * 4096 for _ in range(31))
with open(out, "w", newline="\n") as f:
    f.write("SODOSMAP1\nsize %d\ndisk %d\n" % (size, disk))
    for o in offs:
        f.write("crc %d %d\n" % (o, zlib.crc32(os.pread(fd, 4096, o))))
    for e in exts:
        f.write("ext %d %d %d\n" % tuple(e))
print("%s: %d bytes, %d trechos" % (out, size, len(exts)))
