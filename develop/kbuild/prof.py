#!/usr/bin/env python3
"""prof.py - le o anel do "smp prof" (D:\\LOG\\PROF*.BIN ou o "smp prof save")
e diz onde cada CPU passou o tempo: funcoes do kernel (pelo nm do kernel que
estava rodando) ou programa (pid).

  python3 prof.py /d/TEMP/PROFCPU0.BIN [/d/BOOT/KERNEL.ELF] [n]

Cada amostra (uint64) = cpu<<56 | (pid&0xFF)<<48 | rip, tirada no tique do
timer (4 ms). Os rotulos .Lnn do NASM somam na funcao. Um rip logo depois do
"sti; hlt" do kt_idle_loop e CPU parada (ociosa), nao laco.
"""
import struct, bisect, collections, subprocess, sys

prof = sys.argv[1]
elf = sys.argv[2] if len(sys.argv) > 2 else "/d/BOOT/KERNEL.ELF"
top = int(sys.argv[3]) if len(sys.argv) > 3 else 8

syms = []
for l in subprocess.check_output(["nm", "-n", elf], text=True).splitlines():
    p = l.split()
    if len(p) == 3 and p[1] in "tT":
        syms.append((int(p[0], 16), p[2].split(".L")[0]))
addrs = [a for a, _ in syms]
kfirst, klast = syms[0][0], syms[-1][0] + 0x10000

d = open(prof, "rb").read()
per = collections.defaultdict(collections.Counter)
for i in range(len(d) // 8):
    v = struct.unpack_from("<Q", d, i * 8)[0]
    cpu, pid, rip = v >> 56, (v >> 48) & 0xFF, v & 0xFFFFFFFFFFFF
    if kfirst <= rip < klast:
        fn = syms[bisect.bisect_right(addrs, rip) - 1][1]
    else:
        fn = "(programa pid %d)" % pid
    per[cpu][fn] += 1

for cpu in sorted(per):
    t = sum(per[cpu].values())
    print("CPU%d (%d amostras, %.0f s):" % (cpu, t, t * 0.004))
    for fn, k in per[cpu].most_common(top):
        print("  %5.1f%%  %s" % (100.0 * k / t, fn))
