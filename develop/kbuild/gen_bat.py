#!/usr/bin/env python3
"""gen_bat.py - gera KBUILD.BAT: compila o kernel do SODOS dentro do SODOS,
so com as ferramentas daqui (CC.EXE -m64, NASM.EXE, KLD.EXE).

  python3 gen_bat.py      (na VM; le a lista de fontes do Makefile)

Saida em develop\\kbuild\\OUT: KERNEL.ELF (com -q, para o TROCA), KERNEL.BIN
(o que o stage2 carrega) e KERNELMB.ELF (multiboot2 do GRUB, .rela ocultas).
"""
import re, subprocess, os

SRC = '/d/SOURCE/SODOS/src13'
HERE = os.path.dirname(os.path.abspath(__file__))
BS = chr(92)
# relativo ao src13 (o .BAT faz cd para la): o processador de .BAT recusa
# linha longa (a do KLD com caminhos completos tinha 268 caracteres)
K = '..' + BS + 'develop' + BS + 'kbuild'
OUT = K + BS + 'OUT'

mk = open(SRC + '/Makefile').read()
def var(name):
    m = re.search(r'^' + name + r'\s*:?=\s*(.*)$', mk, re.M)
    return m.group(1).split()
shell_c = var('SHELL_CMD_C')
disks_c = var('DISKS_CMD_C')
cmd_o = [c[:-2] + '.o' for c in shell_c + disks_c]
link = re.search(r'-T kernel/linker\.ld -o \$@ (.*)$', mk, re.M).group(1)
order = []
for o in link.split():
    if o == '$(CMD_O)':
        order += cmd_o
    else:
        order.append(o)

ASM = {
    'kernel/kernel_entry.o': 'kernel/kernel_entry.asm',
    'kernel/isr_stubs.o': 'kernel/isr_stubs.asm',
    'kernel/irq_stubs.o': 'kernel/irq_stubs.asm',
    'kernel/modrun.o': 'kernel/modrun.asm',
    'shell/cmd_shutdown.o': 'shell/cmd_shutdown.asm',
    'kernel/ap_blob.o': 'kernel/ap_blob.asm',
    'kernel/multiboot_header.o': 'kernel/multiboot_header.asm',
}

def win(p):
    return p.replace('/', BS)

def objname(o):
    return OUT + BS + o.replace('/', '_')

CC = K + BS + 'CC.EXE -m64 -mno-sse -std=c99 -Ic_compiler' + BS + 'include -I. -Ikernel -Ifs -Inet -Ivideo -Ic_compiler'
NASM = K + BS + 'NASM.EXE'
KLD = K + BS + 'KLD.EXE'
DEFS = '-D format_buf_region=0x80800 -D KERNEL_LOAD=0x01000000 -D FORMAT_BUF_ADDR=0x00080800'

lines = ['D:', 'cd ' + BS + 'SOURCE' + BS + 'SODOS' + BS + 'src13']
# numero de build sequencial: kernel\BUILD + 1 e kernel\version.h novo
lines.append(K + BS + 'BUILDNUM.EXE')
# o ap_blob.asm faz incbin "kernel/ap_tramp.bin": monta antes, no lugar dele
lines.append(NASM + ' -f bin -o kernel' + BS + 'ap_tramp.bin kernel' + BS + 'ap_tramp.asm')
objs = []
# progresso na janela do Command: "[n/total] fonte" antes de cada etapa (a
# LIBC.DLL cede a vez ao WIN durante o build, entao a janela anda)
todos = order + ['kernel/multiboot_header.o', 'kernel/efistub.o']
total = len(todos) + 2
lines.insert(2, 'echo KBUILD: kernel do SODOS compilado no SODOS (' + str(total) + ' etapas; o visual.c leva uns 3 min)')
for n, o in enumerate(todos, 1):
    src = ASM[o] if o in ASM else o[:-2] + '.c'
    lines.append('echo [%d/%d] %s' % (n, total, src))
    # etapa para o SBUILDER (develop/SBUILDER): "n total fonte"
    lines.append('echo %d %d %s > Z:' % (n, total, src) + BS + 'SBUILD.DOS')
    if o in ASM:
        # fonte com '/', como no make da VM: o NASM grava o caminho no
        # STT_FILE, e o TROCA chaveia as static por ele (kernel/x.asm#0:nome)
        lines.append(NASM + ' -f elf64 ' + ASM[o] + ' -o ' + objname(o))
    else:
        c = o[:-2] + '.c'
        if not os.path.exists(SRC + '/' + c):
            raise SystemExit('sem fonte para ' + o)
        lines.append(CC + ' -c ' + win(c) + ' -o ' + objname(o))
lines.append('echo [%d/%d] KLD: kernel.elf e kernel.bin' % (total - 1, total))
lines.append('echo %d %d KLD: kernel.elf e kernel.bin > Z:' % (total - 1, total) + BS + 'SBUILD.DOS')
lines.append(KLD + ' @' + K + BS + 'KLD1.TXT')
lines.append('echo [%d/%d] KLD: kernel multiboot (OUT' % (total, total) + BS + 'KERNELMB.ELF)')
lines.append('echo %d %d KLD: kernel multiboot > Z:' % (total, total) + BS + 'SBUILD.DOS')
lines.append(KLD + ' @' + K + BS + 'KLD2.TXT')
lines.append('echo fim > Z:' + BS + 'SBUILD.DOS')
lines.append('echo KBUILD: pronto')

with open(HERE + '/KBUILD.BAT', 'w', newline='\r\n') as f:
    f.write('\n'.join(lines) + '\n')
# opcoes e objetos do KLD em arquivo (@): kernel.elf + kernel.bin, e o multiboot
with open(HERE + '/KLD1.TXT', 'w', newline='\r\n') as f:
    f.write('-q ' + DEFS + ' -o ' + OUT + BS + 'KERNEL.ELF -bin ' + OUT + BS + 'KERNEL.BIN -map\n')
    f.write('\n'.join(objname(o) for o in order) + '\n')
with open(HERE + '/KLD2.TXT', 'w', newline='\r\n') as f:
    f.write('-multiboot -oculta -q -e multiboot_entry ' + DEFS + ' -o ' + OUT + BS + 'KERNELMB.ELF\n')
    f.write('\n'.join(objname(o) for o in ['kernel/multiboot_header.o', 'kernel/efistub.o'] + order) + '\n')
print(len(lines), 'linhas no KBUILD.BAT;', len(order), 'objetos no kernel')
