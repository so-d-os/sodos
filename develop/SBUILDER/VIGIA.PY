#!/usr/bin/env python3
"""VIGIA.PY - vigia de compilacao do SBUILDER, roda dentro da VM do WSL.

Olha o /proc uma vez por segundo, acha os make/gcc/cc/nasm/ld/link64 em
andamento e grava o estado em Z:\\SBUILD.STA (ou D:\\TEMP\\SBUILD.STA), que o
SBUILDER.EXE le no SODOS. Nao mexe em nenhum build: so observa.

Uma compilacao = um make raiz (ou, sem make, o comando de cima que chamou o
compilador). Com make, o total de etapas vem de um "make -n" com os mesmos
argumentos, na mesma pasta; a etapa atual e a posicao do "-o" do compilador
que esta rodando nessa lista. Sem make, conta os arquivos ja vistos.

Quem liga: VIGIA.SH (o SBUILDER chama pelo "WSL exec"). So uma copia roda.
"""
import fcntl
import os
import re
import subprocess
import sys
import time

STA = '/z/SBUILD.STA' if os.path.isdir('/z') else '/d/TEMP/SBUILD.STA'
COMPILA = {'gcc', 'cc', 'g++', 'nasm', 'x86_64-linux-gnu-gcc', 'zig'}
LIGA = {'ld', 'link', 'link64', 'kld', 'collect2', 'ar', 'x86_64-linux-gnu-ld'}
FONTE = re.compile(r'\.(c|S|s|asm|cc|cpp)$')
EU = os.getpid()
HZ = os.sysconf('SC_CLK_TCK')


def boot_epoch():
    with open('/proc/stat') as f:
        for l in f:
            if l.startswith('btime'):
                return int(l.split()[1])
    return int(time.time())


BOOT = boot_epoch()


def le_procs():
    """pid -> dict(ppid, argv, cwd, inicio)"""
    ps = {}
    for d in os.listdir('/proc'):
        if not d.isdigit():
            continue
        pid = int(d)
        try:
            with open('/proc/%d/cmdline' % pid, 'rb') as f:
                argv = f.read().decode('latin-1').split('\0')
            if argv and argv[-1] == '':
                argv.pop()
            if not argv:
                continue
            with open('/proc/%d/stat' % pid) as f:
                st = f.read()
            campos = st[st.rindex(')') + 2:].split()
            ps[pid] = {'ppid': int(campos[1]), 'argv': argv,
                       'inicio': BOOT + int(campos[19]) // HZ, 'cwd': None}
        except (OSError, ValueError, IndexError):
            continue
    return ps


def cwd_de(ps, pid):
    p = ps[pid]
    if p['cwd'] is None:
        try:
            p['cwd'] = os.readlink('/proc/%d/cwd' % pid)
        except OSError:
            p['cwd'] = '?'
    return p['cwd']


def base(argv):
    return os.path.basename(argv[0])


def apos(argv, opcao):
    for i, a in enumerate(argv[:-1]):
        if a == opcao:
            return argv[i + 1]
    return ''


def saida_de(argv):
    """O arquivo que o comando grava: -o X, ou /out:X do link64."""
    o = apos(argv, '-o')
    if o:
        return o
    for a in argv[1:]:
        if a.startswith('/out:'):
            return a[5:]
    return ''


def sem_c(args):
    """Tira o -C PASTA: o make ja entrou nela (a sonda roda na pasta dele)."""
    r, pula = [], False
    for a in args:
        if pula:
            pula = False
        elif a in ('-C', '--directory'):
            pula = True
        elif a.startswith('-C') or a.startswith('--directory='):
            pass
        else:
            r.append(a)
    return r


def tipo_proc(argv):
    """'make', 'compila', 'liga' ou ''."""
    b = base(argv)
    if b in ('make', 'gmake'):
        return 'make'
    if b in COMPILA:
        if b == 'nasm' or '-c' in argv or '-S' in argv or '-E' in argv:
            return 'compila'
        # sem -c: com fonte compila e liga de uma vez (build/cc -o X.EXE x.c);
        # so com .o, liga; sem nada, so pergunta a versao
        if any(not a.startswith('-') and FONTE.search(a) for a in argv[1:]):
            return 'compila'
        return 'liga' if any(a.endswith('.o') for a in argv[1:]) else ''
    if b in LIGA:
        return 'liga'
    return ''


def fonte_de(argv):
    for a in reversed(argv[1:]):
        if not a.startswith('-') and FONTE.search(a):
            return a
    return ''


def alvo_make(cwd, argv):
    """Kernel/Wine pelo make raiz; '' se nao da para dizer."""
    args = ' '.join(argv[1:])
    pasta = cwd.rstrip('/')
    sub = apos(argv, '-C').rstrip('/')
    if pasta.endswith('/wine') or sub.endswith('wine') or 'WINE.DLL' in args:
        return 'Wine'
    if pasta.endswith('/wsl') or sub.endswith('wsl'):
        return 'WSL.EXE'
    if pasta.endswith('/c_compiler') or sub.endswith('c_compiler'):
        return 'Apps (c_compiler)'
    if re.search(r'kernel|os\.img|\breal\b|\bsend\b', args):
        return 'Kernel'
    return ''


def alvo_arquivo(cwd, src, argv):
    p = os.path.normpath(os.path.join(cwd, src)) if src else cwd
    if '/wine/' in p + '/':
        return 'Wine'
    if '/wsl/' in p + '/':
        return 'WSL.EXE'
    if '/qemu' in p:
        return 'QEMU'
    if '/c_compiler/' in p + '/':
        return 'Apps (c_compiler)'
    if re.search(r'/(kernel|fs|net|video|shell|disks|drivers)/[^/]+$', p) or '-Ikernel' in argv:
        return 'Kernel'
    return 'Outro'


def etapas_do_make(saida):
    """Lista de saidas (-o) dos comandos de compilar/ligar do make -n, na ordem."""
    lista = []
    for l in saida.replace('\\\n', ' ').split('\n'):
        t = l.split()
        cmd = True
        for i, a in enumerate(t):
            if cmd and (os.path.basename(a) in COMPILA or os.path.basename(a) in LIGA):
                resto = t[i:]
                for j, b in enumerate(resto):
                    if b in ('&&', ';', '||', '|'):
                        resto = resto[:j]
                        break
                o = saida_de(resto)
                lista.append(o or resto[-1])
                break
            cmd = a in ('&&', ';', '||')
    return lista


class Build:
    def __init__(self, chave, inicio):
        self.chave = chave
        self.inicio = inicio
        self.alvo = ''
        self.alvo_fixo = False
        self.pasta = ''
        self.cmd = ''
        self.lista = None       # saidas do make -n; None = sem total
        self.sonda = None       # Popen do make -n
        self.sonda_t = 0
        self.feito = 0
        self.antes = 0          # etapas vistas que nao estao na lista
        self.pos = 0            # posicao na lista
        self.arq = ''
        self.fase = 'preparando'
        self.vistos = set()
        self.visto_em = time.time()

    def total(self):
        return self.antes + len(self.lista) if self.lista else 0


def ambiente(pid):
    env = {}
    try:
        with open('/proc/%d/environ' % pid, 'rb') as f:
            for kv in f.read().decode('latin-1').split('\0'):
                if '=' in kv:
                    k, v = kv.split('=', 1)
                    env[k] = v
    except OSError:
        env = dict(os.environ)
    for k in ('MAKEFLAGS', 'MFLAGS', 'MAKELEVEL'):
        env.pop(k, None)
    return env


def limpa(s, n=200):
    s = ''.join(c if 32 <= ord(c) < 127 else '?' for c in s)
    return s[:n]


def grava(seq, builds, ultimo):
    agora = int(time.time())
    l = ['SBUILD 1', 'seq=%d' % seq, 'agora=%d' % agora, 'n=%d' % len(builds)]
    for i, b in enumerate(builds):
        p = 'b%d.' % i
        l += [p + 'alvo=' + (b.alvo or 'Preparando'), p + 'pasta=' + limpa(b.pasta),
              p + 'cmd=' + limpa(b.cmd), p + 'inicio=%d' % b.inicio,
              p + 'feito=%d' % b.feito, p + 'total=%d' % b.total(),
              p + 'arq=' + limpa(b.arq), p + 'fase=' + b.fase]
    if ultimo:
        l += ['u.alvo=' + ultimo['alvo'], 'u.fim=%d' % ultimo['fim'], 'u.dur=%d' % ultimo['dur'],
              'u.feito=%d' % ultimo['feito'], 'u.total=%d' % ultimo['total'],
              'u.ok=%d' % ultimo['ok'], 'u.cmd=' + limpa(ultimo['cmd'])]
    l.append('FIM')
    try:
        with open(STA, 'w', newline='\r\n') as f:
            f.write('\n'.join(l) + '\n')
    except OSError:
        pass


def main():
    trava = open('/tmp/sbvigia.lock', 'w')
    try:
        fcntl.flock(trava, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return 0
    with open('/tmp/sbvigia.pid', 'w') as f:
        f.write(str(EU))
    builds = {}
    ultimo = None
    seq = 0
    t_grava = 0
    while True:
        ps = le_procs()

        def meu(pid):
            # descendente do vigia (o make -n da sonda e os filhos dele)?
            for _ in range(64):
                if pid == EU:
                    return True
                if pid not in ps:
                    return False
                pid = ps[pid]['ppid']
            return False

        def raiz(pid):
            """(chave, pid do make raiz ou 0)"""
            mk = 0
            topo = pid
            p = pid
            for _ in range(64):
                if p not in ps or p <= 1:
                    break
                if tipo_proc(ps[p]['argv']) == 'make':
                    mk = p
                pai = ps[p]['ppid']
                # para no agente/init/bash do console: o comando de cima
                if 'sodos-agent' in ' '.join(ps[pai]['argv'][:2]) if pai in ps else True:
                    topo = p
                    break
                if ps[pai]['ppid'] <= 1 and base(ps[pai]['argv']).lstrip('-') in ('bash', 'sh'):
                    topo = p      # filho do bash do console (Ctrl+F10)
                    break
                topo = p
                p = pai
            return (mk or topo), mk

        vivos = set()
        ativos = {}   # chave -> (pid, tipo) do compilador mais novo
        for pid, p in ps.items():
            t = tipo_proc(p['argv'])
            if not t or meu(pid):
                continue
            if t == 'make' and ('-n' in p['argv'] or '--dry-run' in p['argv'] or '-q' in p['argv']):
                continue
            chave, mk = raiz(pid)
            vivos.add(chave)
            b = builds.get(chave)
            if not b:
                dono = ps.get(chave, p)
                b = builds[chave] = Build(chave, dono['inicio'])
                b.pasta = cwd_de(ps, chave) if chave in ps else cwd_de(ps, pid)
                b.cmd = ' '.join(dono['argv'])
                if mk:
                    a = alvo_make(cwd_de(ps, mk), ps[mk]['argv'])
                    if a:
                        b.alvo, b.alvo_fixo = a, True
                    try:
                        b.sonda = subprocess.Popen(
                            ['make', '-n'] + sem_c(ps[mk]['argv'][1:]), cwd=cwd_de(ps, mk),
                            env=ambiente(mk), stdin=subprocess.DEVNULL,
                            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
                        os.set_blocking(b.sonda.stdout.fileno(), False)
                        b.sonda_buf = b''
                        b.sonda_t = time.time()
                    except OSError:
                        b.sonda = None
            b.visto_em = time.time()
            if t != 'make':
                ant = ativos.get(chave)
                if not ant or pid > ant[0]:
                    ativos[chave] = (pid, t)

        for chave, b in list(builds.items()):
            # resultado do make -n
            if b.sonda:
                try:
                    d = b.sonda.stdout.read()
                    if d:
                        b.sonda_buf += d
                except OSError:
                    pass
                if b.sonda.poll() is not None:
                    try:
                        d = b.sonda.stdout.read()
                        if d:
                            b.sonda_buf += d
                    except OSError:
                        pass
                    lista = etapas_do_make(b.sonda_buf.decode('latin-1'))
                    # o que ja foi visto e esta na lista nao conta como "antes"
                    b.antes = len([m for m in b.vistos if m not in lista])
                    b.lista = lista or None
                    b.sonda = None
                elif time.time() - b.sonda_t > 60:
                    b.sonda.kill()
                    b.sonda = None
            if chave in ativos:
                pid, t = ativos[chave]
                argv = ps[pid]['argv']
                cwd = cwd_de(ps, pid)
                src = fonte_de(argv)
                out = saida_de(argv)
                b.fase = 'compilando' if t == 'compila' else 'ligando'
                b.arq = src if t == 'compila' and src else (out or base(argv))
                if not b.alvo_fixo:
                    b.alvo = alvo_arquivo(cwd, src or out, argv)
                marca = out or src or base(argv)
                if marca not in b.vistos:
                    b.vistos.add(marca)
                    if not b.lista or marca not in b.lista:
                        b.antes += 1      # etapa fora da lista do make -n (feita antes dela)
                if b.lista:
                    for i in range(b.pos, len(b.lista)):
                        if b.lista[i] == marca:
                            b.pos = i
                            break
                    b.feito = b.antes + b.pos
                else:
                    b.feito = len(b.vistos) - 1
            # terminou? make raiz sumiu, ou (sem make) nada ha 4 s
            acabou = chave not in vivos and (chave not in ps or time.time() - b.visto_em > 4)
            if acabou:
                if b.sonda:
                    b.sonda.kill()
                tot = b.total()
                feito = b.feito + 1 if (b.arq or b.feito) else 0
                if tot and feito > tot:
                    feito = tot
                # deu certo? a ultima saida da lista existe e e mais nova que o inicio
                ok = -1
                if b.lista:
                    try:
                        m = os.stat(os.path.join(b.pasta, b.lista[-1])).st_mtime
                        ok = 1 if m >= b.inicio - 1 else 0
                    except OSError:
                        ok = 0
                    if ok == 1:
                        feito = tot
                ultimo = {'alvo': b.alvo or 'Outro', 'fim': int(time.time()), 'ok': ok,
                          'dur': max(0, int(time.time()) - b.inicio), 'feito': feito,
                          'total': tot, 'cmd': b.cmd}
                del builds[chave]

        agora = time.time()
        if builds or agora - t_grava >= 3:
            seq += 1
            grava(seq, sorted(builds.values(), key=lambda x: x.inicio), ultimo)
            t_grava = agora
        time.sleep(1)


if __name__ == '__main__':
    sys.exit(main())
