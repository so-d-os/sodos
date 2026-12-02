#!/usr/bin/env python3
"""faltam.py - imports de um EXE/DLL que o WINE.DLL nao tem.

    faltam.py WINE32.ELF PROGRAMA.EXE

Le as tabelas *_syms do ELF (nomes das funcoes embutidas) e os imports do
PE (32 ou 64 bits). Mostra, por DLL, o que falta. Ordinais aparecem como #n.
"""
import struct
import subprocess
import sys


def table_names(elf):
    data = open(elf, "rb").read()
    phoff, = struct.unpack_from("<I", data, 28)
    phnum, = struct.unpack_from("<H", data, 44)
    segs = []
    for i in range(phnum):
        t, off, va, pa, fsz, msz = struct.unpack_from("<IIIIII", data, phoff + 32 * i)
        if t == 1:
            segs.append((va, off, fsz))

    def o(va):
        for v, of, f in segs:
            if v <= va < v + f:
                return of + va - v
        return None

    names = set()
    for l in subprocess.run(["nm", elf], capture_output=True, text=True).stdout.split("\n"):
        p = l.split()
        if len(p) == 3 and p[2].endswith("_syms") and p[1] in "dDrR":
            va = int(p[0], 16)
            while True:
                np, fp = struct.unpack_from("<II", data, o(va))
                if not np:
                    break
                s = o(np)
                names.add(data[s:data.index(b"\0", s)].decode("latin1"))
                va += 8
    return names


def pe_imports(path):
    f = open(path, "rb").read()
    pe, = struct.unpack_from("<I", f, 0x3C)
    nsec, = struct.unpack_from("<H", f, pe + 6)
    optsz, = struct.unpack_from("<H", f, pe + 20)
    o = pe + 24
    magic, = struct.unpack_from("<H", f, o)
    w = 4 if magic == 0x10B else 8
    dirs = o + (96 if w == 4 else 112)
    secs = [struct.unpack_from("<IIII", f, o + optsz + 40 * i + 8) for i in range(nsec)]

    def r2o(r):
        for vs, va, rs, rp in secs:
            if va <= r < va + max(vs, rs):
                return r - va + rp

    def cs(x):
        return f[x:f.index(b"\0", x)].decode("latin1")

    out = {}
    for di in (1, 13):
        rva, = struct.unpack_from("<I", f, dirs + 8 * di)
        if not rva:
            continue
        p = r2o(rva)
        while True:
            if di == 1:
                olt, _, _, nm, iat = struct.unpack_from("<IIIII", f, p)
                p += 20
            else:
                at, nm, hmod, iat, olt = struct.unpack_from("<IIIII", f, p)[:5]
                p += 32
            if not nm:
                break
            d = cs(r2o(nm)).lower()
            t = r2o(olt or iat)
            while True:
                v = int.from_bytes(f[t:t + w], "little")
                t += w
                if not v:
                    break
                if v >> (8 * w - 1):
                    n = "#%d" % (v & 0xFFFF)
                else:
                    n = cs(r2o(v & 0x7FFFFFFF) + 2)
                out.setdefault(d, []).append(n)
    return out


have = table_names(sys.argv[1])
tot = miss = 0
for d, ns in pe_imports(sys.argv[2]).items():
    m = [n for n in ns if n not in have]
    tot += len(ns)
    miss += len(m)
    if m:
        print("%s (%d de %d): %s" % (d, len(m), len(ns), " ".join(m)))
print("faltam %d de %d imports" % (miss, tot))
