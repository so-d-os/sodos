#!/usr/bin/env python3
"""genargs.py - quantos bytes de argumentos cada funcao stdcall do Win32 tira
da pilha, para os stubs do WINE32 (k32.c gen_stub, docs/07-32bits.md).

    genargs.py DIR_LIBS_MINGW_I686 > dll/w32args.c

Le as bibliotecas de importacao do mingw i686 (__imp__Nome@N) das DLLs
abaixo. Guarda so o hash FNV-1a de 32 bits do nome (ordenado) e N/4: uma
funcao que o WINE32 nao tem vira "devolve 0" com o 'ret N' certo, sem
desalinhar a pilha do programa. Nome com dois N diferentes fica de fora.
"""
import os
import re
import subprocess
import sys

DLLS = ("kernel32 user32 gdi32 advapi32 comctl32 comdlg32 shell32 ole32 oleaut32 winspool wininet "
        "winmm usp10 version shlwapi imm32 msimg32 uxtheme ws2_32 wsock32 netapi32 mpr ntdll gdiplus "
        "crypt32 winhttp oleacc olepro32 urlmon psapi setupapi dbghelp iphlpapi secur32 rpcrt4 "
        "userenv wtsapi32 msacm32 avifil32 hhctrl dwmapi").split()


def fnv(s):
    h = 0x811C9DC5
    for c in s.encode():
        h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF
    return h


def main():
    libdir = sys.argv[1]
    nm = "i686-w64-mingw32-nm"
    seen = {}
    for d in DLLS:
        p = os.path.join(libdir, "lib%s.a" % d)
        if not os.path.exists(p):
            continue
        out = subprocess.run([nm, "-g", p], capture_output=True, text=True).stdout
        for m in re.finditer(r"__imp__([A-Za-z_][A-Za-z0-9_]*)@(\d+)$", out, re.M):
            seen.setdefault(m.group(1), set()).add(int(m.group(2)))
    tab = {}
    for n, s in seen.items():
        if len(s) != 1:
            continue
        h = fnv(n)
        v = next(iter(s)) // 4
        if h in tab and tab[h] != v:
            tab[h] = None
        else:
            tab[h] = v
    keys = sorted(k for k, v in tab.items() if v is not None and v < 256)
    print("/* gerado por wine/scripts/genargs.py das bibliotecas do mingw i686: nao editar */")
    print("#include <stdint.h>")
    print("const uint32_t w32args_n = %d;" % len(keys))
    print("const uint32_t w32args_hash[] = {")
    for i in range(0, len(keys), 8):
        print("  " + ", ".join("0x%08x" % k for k in keys[i:i + 8]) + ",")
    print("};")
    print("const uint8_t w32args_dw[] = {")
    for i in range(0, len(keys), 24):
        print("  " + ", ".join(str(tab[k]) for k in keys[i:i + 24]) + ",")
    print("};")


main()
