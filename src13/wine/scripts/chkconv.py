#!/usr/bin/env python3
"""chkconv.py - confere a convencao de chamada das funcoes do WINE32.

    chkconv.py WINE32.ELF DIR_LIBS_MINGW_I686 [nome...]

No Windows de 32 bits a API e stdcall (quem e chamado tira N bytes da pilha:
'ret $N') e o CRT e cdecl ('ret'). Um erro aqui nao aparece no x64 e no i386
desalinha a pilha do programa. Para cada funcao das tabelas *_syms do
WINE32.ELF, compara o 'ret' dela com a decoracao das bibliotecas de
importacao do mingw (_Nome@N = stdcall com N bytes; _Nome = cdecl).
Sai com 1 se ha diferencas.
"""
import glob
import os
import re
import struct
import subprocess
import sys


def mingw_conv(libdir):
    nm = None
    for c in ("i686-w64-mingw32-nm", "/tmp/mingw/usr/bin/i686-w64-mingw32-nm", "nm"):
        if c == "nm" or os.path.exists(c) or subprocess.call(["which", c], stdout=subprocess.DEVNULL) == 0:
            nm = c
            break
    conv = {}
    for lib in glob.glob(os.path.join(libdir, "lib*.a")):
        base = os.path.basename(lib)
        if base.startswith(("libmingw", "libgcc", "libstdc", "libssp", "libquadmath", "libatomic")):
            continue
        out = subprocess.run([nm, "-g", lib], capture_output=True, text=True).stdout
        for m in re.finditer(r"\b[TID] __imp__([A-Za-z_][\w]*?)(?:@(\d+))?$", out, re.M):
            name, n = m.group(1), m.group(2)
            conv.setdefault(name, set()).add(int(n) if n is not None else -1)
    return conv


def main():
    elf, libdir = sys.argv[1], sys.argv[2]
    only = set(sys.argv[3:])
    data = open(elf, "rb").read()
    phoff, = struct.unpack_from("<I", data, 28)
    phnum, = struct.unpack_from("<H", data, 44)
    segs = []
    for i in range(phnum):
        t, off, va, pa, fsz, msz = struct.unpack_from("<IIIIII", data, phoff + 32 * i)
        if t == 1:
            segs.append((va, off, fsz))

    def rd(va, n):
        for v, o, f in segs:
            if v <= va < v + f:
                return data[o + va - v:o + va - v + n]
        return None

    def cstr(va):
        b = b""
        while True:
            c = rd(va, 1)
            if not c or c == b"\0":
                return b.decode("latin1")
            b += c
            va += 1

    syms = subprocess.run(["nm", "-S", elf], capture_output=True, text=True).stdout.split("\n")
    fsize, tables, byaddr = {}, [], {}
    for l in syms:
        p = l.split()
        if len(p) == 4:
            a, sz, t, n = int(p[0], 16), int(p[1], 16), p[2], p[3]
            if t in "tT":
                fsize[a] = max(fsize.get(a, 0), sz)
                byaddr.setdefault(a, n)
            if n.endswith("_syms") and t in "dDrR":
                tables.append((n, a))
    dis_cache = {}

    def pops(a):
        if a in dis_cache:
            return dis_cache[a]
        sz = fsize.get(a)
        if not sz:
            dis_cache[a] = None
            return None
        out = subprocess.run(["objdump", "-d", "--no-show-raw-insn", "--start-address=%d" % a,
                              "--stop-address=%d" % (a + sz), elf], capture_output=True, text=True).stdout
        rs = set()
        for m in re.finditer(r"\bret[lw]?\s*(\$0x[0-9a-f]+)?", out):
            rs.add(int(m.group(1)[1:], 16) if m.group(1) else 0)
        dis_cache[a] = rs
        return rs

    conv = mingw_conv(libdir)
    bad = 0
    seen = set()
    for tn, ta in tables:
        va = ta
        while True:
            e = rd(va, 8)
            if not e:
                break
            np, fp = struct.unpack("<II", e)
            if np == 0:
                break
            va += 8
            name = cstr(np)
            if name in seen or (only and name not in only):
                continue
            seen.add(name)
            exp = conv.get(name)
            got = pops(fp)
            if not exp or got is None or not got:
                continue
            if len(exp) > 1:
                continue
            e1 = next(iter(exp))
            g = sorted(got)
            want = 0 if e1 < 0 else e1
            if g != [want]:
                bad += 1
                print("%-36s %-12s esperado %-8s tem ret %s  (%s)" % (
                    name, tn, "cdecl" if e1 < 0 else "@%d" % e1, ",".join("$%d" % x for x in g),
                    byaddr.get(fp, "?")))
    print("chkconv: %d funcoes conferidas, %d diferentes" % (len(seen), bad))
    sys.exit(1 if bad else 0)


main()
