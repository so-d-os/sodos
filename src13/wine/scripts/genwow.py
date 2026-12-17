#!/usr/bin/env python3
"""genwow.py - chamadas ao kernel do WINE32 (docs/07-32bits.md).

    genwow.py SO_H OUT32_S OUT64_C fonte.c...

Acha os k_* usados nas fontes do WINE32, pega os prototipos no so.h (e na
lista EXTRA abaixo, para os que o WINE.DLL declara sozinho) e gera:

  OUT32_S  (i386)   k_xxx: movl $indice, %eax; jmp wow_kcall32
                    + wow_knames (nomes, para o k_dl_sym do wow.c)
  OUT64_C  (x86-64) uint64_t wow64_kcall(uint32_t i, const uint32_t* a):
                    chama o k_xxx de verdade com os argumentos de 32 bits

Argumento de 64 bits (uint64_t etc.) ocupa duas palavras da pilha de 32 bits.
Os nomes em SPECIAL64 vao para wow64_<nome> (wow64.c) em vez do k_* direto;
os de RAW32 ganham o stub com o nome wowk_<nome> (o wow.c faz o k_<nome>).
"""
import re
import sys

EXTRA = """
void k_win_teb(void* teb);
unsigned k_getpid(void);
void* k_malloc_shared(unsigned n);
void k_free_shared(void* p);
void* k_hmalloc(unsigned long long n, unsigned long long align);
void k_hfree(void* p);
void* k_hmalloc_shared(unsigned long long n, unsigned long long align);
void k_hfree_shared(void* p);
void k_hminfo(uint64_t* quota, uint64_t* used, uint64_t* total_ram);
uint64_t k_vm_reserve(uint64_t size, uint64_t align, uint64_t at);
int k_vm_commit(uint64_t va, uint64_t size, int prot);
int k_vm_decommit(uint64_t va, uint64_t size);
int k_vm_release(uint64_t va);
int k_vm_protect(uint64_t va, uint64_t size, int prot, int* old);
int k_vm_query(uint64_t va, void* out);
int k_vm_alias(uint64_t va, uint64_t phys, uint64_t size, int prot);
int k_svc_get(const char* name, void* out, int max);
int k_svc_set(const char* name, void* p);
int k_capture_slots(void);
int k_win_launch_arg(const char* exe, const char* arg);
void* k_win_lowmem(unsigned addr, unsigned size);
int k_fwrite_at(const char* path, unsigned off, const char* data, int len, unsigned nsize);
int k_gui_cursor(int forma);
int k_gui_warp(int x, int y);
"""

# o lado 64 trata (wow64.c): base do FS, argv, ponteiros de 64 bits
SPECIAL64 = {"k_win_teb", "k_exec", "k_exec_capture", "k_dl_sym", "k_hmalloc", "k_hmalloc_shared",
             "k_hfree", "k_hfree_shared", "k_vm_reserve", "k_vm_commit", "k_vm_decommit",
             "k_vm_release", "k_vm_protect", "k_vm_query", "k_vm_alias", "k_win_lowmem",
             "k_svc_get"}
# o lado 32 trata (wow.c): callbacks e ponteiros de funcao
RAW32 = {"k_thread_create", "k_fault_entry", "k_dl_sym"}

W64 = re.compile(r"\b(u?int64_t|long\s+long|uint64)\b")


def split_params(s):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def parse(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    protos = {}
    for m in re.finditer(r"([A-Za-z_][\w \*]*?)\b(k_\w+)\s*\(((?:[^;{}()]|\([^()]*\))*)\)\s*;", text):
        ret, name, params = " ".join(m.group(1).split()), m.group(2), m.group(3).strip()
        if ret.startswith("static") or ret.startswith("typedef") or "return" in ret:
            continue
        ps = [] if params in ("", "void") else split_params(params)
        protos[name] = (ret, ps)
    return protos


def kind(t):
    """'p' ponteiro, 'q' 64 bits, 'i' int com sinal, 'u' sem sinal"""
    if "*" in t or "(" in t:
        return "p"
    if W64.search(t):
        return "q"
    if "unsigned" in t or "uint" in t or "size_t" in t:
        return "u"
    return "i"


def main():
    so_h, out32, out64, srcs = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
    protos = parse(open(so_h, encoding="latin1").read())
    protos.update(parse(EXTRA))
    used = set()
    for f in srcs:
        used |= set(re.findall(r"\b(k_[a-z0-9_]+)\b", open(f, encoding="latin1").read()))
        used |= set(re.findall(r'"(k_[a-z0-9_]+)"', open(f, encoding="latin1").read()))
    names = sorted(n for n in used if n in protos)
    missing = []
    if missing:
        sys.stderr.write("genwow: sem prototipo (ignorados): %s\n" % " ".join(missing))

    s32 = ["/* gerado por wine/scripts/genwow.py: nao editar */", "\t.text"]
    for i, n in enumerate(names):
        sym = ("wowk_" + n[2:]) if n in RAW32 else n
        s32 += ["\t.globl %s" % sym, "\t.type %s,@function" % sym, "%s:" % sym,
                "\tmovl $%d, %%eax" % i, "\tjmp wow_kcall32", "\t.size %s, .-%s" % (sym, sym)]
    s32 += ["\t.section .rodata", "\t.globl wow_knum", "wow_knum: .long %d" % len(names),
            "\t.globl wow_kstubs", "wow_kstubs:"]
    s32 += ["\t.long %s" % (("wowk_" + n[2:]) if n in RAW32 else n) for n in names]
    s32 += [
            "\t.globl wow_knames", "wow_knames:"]
    s32 += ["\t.long .Lkn%d" % i for i in range(len(names))]
    for i, n in enumerate(names):
        s32.append('.Lkn%d: .asciz "%s"' % (i, n))
    s32.append('\t.section .note.GNU-stack,"",@progbits')
    open(out32, "w").write("\n".join(s32) + "\n")

    c = ["/* gerado por wine/scripts/genwow.py: nao editar */", "#include <stdint.h>"]
    for n in names:
        ret, ps = protos[n]
        rk = kind(ret) if ret != "void" else "v"
        rt = "void*" if rk == "p" else ("uint64_t" if rk == "q" else ("void" if rk == "v" else
              ("unsigned" if rk == "u" else "int")))
        pt = []
        for p in ps:
            k = kind(p)
            pt.append({"p": "void*", "q": "uint64_t", "u": "unsigned", "i": "int"}[k])
        fn = ("wow64_" + n[2:]) if n in SPECIAL64 else n
        if n in SPECIAL64:
            c.append("%s %s(%s);" % (rt, fn, ", ".join(pt) or "void"))
        else:
            c.append("typedef %s (*wk_%s)(%s);" % (rt, n, ", ".join(pt) or "void"))
    c.append("void* k_dl_sym(int handle, const char* name, const void* caller);")
    c.append("const char* const wow64_knames[] = {%s};" % ", ".join('"%s"' % n for n in names))
    c.append("const int wow64_knum = %d;" % len(names))
    c.append("static void* kp[%d];" % max(1, len(names)))
    c.append("uint64_t wow64_kmissing(uint32_t i); /* wow64.c */")
    c.append("uint64_t wow64_kcall(uint32_t i, const uint32_t* a) {")
    c.append("  switch (i) {")
    for i, n in enumerate(names):
        ret, ps = protos[n]
        rk = kind(ret) if ret != "void" else "v"
        args, w = [], 0
        for p in ps:
            k = kind(p)
            if k == "p":
                args.append("(void*)(uintptr_t)a[%d]" % w)
                w += 1
            elif k == "q":
                args.append("((uint64_t)a[%d] | (uint64_t)a[%d] << 32)" % (w, w + 1))
                w += 2
            elif k == "u":
                args.append("(unsigned)a[%d]" % w)
                w += 1
            else:
                args.append("(int)a[%d]" % w)
                w += 1
        if n in SPECIAL64:
            call = "wow64_%s(%s)" % (n[2:], ", ".join(args))
            pre = ""
        else:
            call = "((wk_%s)kp[%d])(%s)" % (n, i, ", ".join(args))
            pre = 'if (!kp[%d] && !(kp[%d] = k_dl_sym(0, "%s", 0))) return wow64_kmissing(%d); ' % (i, i, n, i)
        if rk == "v":
            body = "%s; return 0;" % call
        elif rk == "p":
            body = "return (uint64_t)(uintptr_t)%s;" % call
        elif rk == "q":
            body = "return %s;" % call
        elif rk == "u":
            body = "return (uint32_t)%s;" % call
        else:
            body = "return (uint32_t)(int)%s;" % call
        c.append("    case %d: %s%s" % (i, pre, body))
    c.append("  }")
    c.append("  return (uint64_t)-1;")
    c.append("}")
    open(out64, "w").write("\n".join(c) + "\n")


main()
