#!/usr/bin/env python3
# Divide x86/insnsa.c (4 MB, 2600+ tabelas static) em partes menores: o cc
# do SODOS guarda a arvore inteira na memoria e fica "sem memoria" no
# arquivo inteiro. As tabelas deixam de ser static (nomes instrux_* sao
# unicos) e a ultima parte declara todas como extern e traz nasm_instructions.
# Uso: python3 split_insnsa.py nasm-3.02/x86 N
import re, sys

d = sys.argv[1]
n = int(sys.argv[2]) if len(sys.argv) > 2 else 10
src = open(d + "/insnsa.c", encoding="latin-1").read()

head_end = src.index("static const struct itemplate")
head = src[:head_end]
tab_at = src.index("const struct itemplate_list nasm_instructions")
body = src[head_end:tab_at]
table = src[tab_at:]

blocks = re.split(r"(?=^static const struct itemplate )", body, flags=re.M)
blocks = [b for b in blocks if b.strip()]
decls = []
for b in blocks:
    m = re.match(r"static const struct itemplate (\w+)\[(\d+)\]", b)
    decls.append("extern const struct itemplate %s[%s];\n" % (m.group(1), m.group(2)))

per = (len(blocks) + n - 1) // n
for i in range(n):
    part = blocks[i * per:(i + 1) * per]
    with open("%s/sodos_insnsa_%d.c" % (d, i + 1), "w", encoding="latin-1") as f:
        f.write(head)
        for b in part:
            f.write(b.replace("static const struct itemplate", "const struct itemplate", 1))
with open("%s/sodos_insnsa_0.c" % d, "w", encoding="latin-1") as f:
    f.write(head)
    f.writelines(decls)
    f.write("\n")
    f.write(table)
print(len(blocks), "tabelas em", n, "partes +", "sodos_insnsa_0.c")
