# Harbour no SODOS

O Harbour 3.2.1dev (`core/`, clone do GitHub) compilado com o `cc` do SODOS: o compilador
`HARBOUR.EXE`, o `HBPP.EXE` e as bibliotecas de execução (vm, rtl, rdd com NTX/CDX/NSX/FPT,
macro, codepages, línguas, PCRE, zlib, depurador). Os programas `.prg` são compilados e
ligados dentro do SODOS.

## Instalação

`sh build.sh install` copia tudo para `D:\HARBOUR`: `BIN` (HARBOUR.EXE, HBPP.EXE),
`LIB\HARBOUR.LIB` e `INCLUDE` (os `.ch` e `.h`). O `D:\HARBOUR\BIN\HBMK.BAT` aponta para
essa pasta e não é regravado. O `AUTOEXEC.BAT` põe `D:\HARBOUR\BIN` no PATH; numa sessão
aberta antes disso, rode `D:\HARBOUR\BIN\HBPATH.BAT`.

## Compilar um programa no SODOS

```
cd \pasta\do\programa
HBMK nome
```

(`bin\HBMK.BAT`, nesta pasta, faz o mesmo com a árvore de desenvolvimento.)

O `HBMK.BAT nome` roda o `HARBOUR.EXE` em `nome.prg` (gera `nome.c`) e o `cc` com a
`lib\HARBOUR.LIB` (gera `nome.EXE`). O ligador só tira da biblioteca o que o programa usa;
um "hello" fica com 2,7 MB. Para vários `.prg`, rode o `HARBOUR.EXE` em cada um e passe
todos os `.c` na linha do `cc` (copie a do `HBMK.BAT`).

## Refazer o Harbour (na VM)

```
sh build.sh          tudo: compilador e bibliotecas (~1 min do zero)
sh build.sh comp     só o HARBOUR.EXE e o HBPP.EXE
sh build.sh rt       só as bibliotecas
sh build.sh rtl vm   só compila essas pastas de core/src
```

`FORCE=1` recompila tudo, `ONLY=arq.c` um arquivo, `NERR=20` mostra mais linhas de erro.
Os `.obj` ficam em `/tmp/hb`; saem para `bin/` e `lib/`. As listas de fontes vêm dos
`Makefile` do próprio Harbour. Os `.prg` do Harbour (rtl, rdd, debug) passam pelo
`HARBOUR.EXE` rodando no `soxrun`; só o `HBPP.EXE` roda no SODOS de verdade (gera
`pptable.c` e `hbverbld.h`, uma vez).

Numa árvore nova do Harbour, o `build.sh` aplica `sodos/core.patch` e copia
`sodos/gtsodos/`. Depois de mudar algo em `core/`, atualize o patch:
`cd core && git diff > ../sodos/core.patch`.

## O que foi adaptado

O SODOS entra como um Unix genérico (`-DHB_OS_SODOS -DHB_OS_UNIX`): a libc é do tipo POSIX
e aceita `/` nos caminhos.

- **Inicialização dos módulos** (`include/hbinit.h`, `sodos/hbsodos.c`). O `cc` não tem
  `__attribute__((constructor))` nem seções com nome. Cada função de inicialização (tabela
  de símbolos de um `.prg`, codepage, RDD, terminal) deixa na área de dados um registro
  marcado, e `hb_sodos_init()`, chamada no `main`, percorre a imagem do programa e chama
  as que entraram no EXE. Assim a seleção da `.LIB` continua valendo.
- **Terminal GTSODOS** (`core/src/rtl/gtsodos`). Usa a tela de células do kernel
  (`k_vput`, `k_cursor`, `k_textsize`, `k_trygetc`): cores, caixas, `@ SAY/GET`, `READ`,
  `Inkey` com as teclas do Clipper, e acompanha o tamanho da janela do Command. Com a
  saída desviada (`prog > arq`, API) não há tela de células e o programa usa o GTSTD.
- **O que falta na libc** (`sodos/*.h`, `sodos/hbsodos.c`): `select`, `pread`, `pwrite`,
  `times`, `utime`, `statvfs`, `chmod`, `link`... e o `fcntl`, que na libc só devolve
  ENOSYS.

## Limites

- **Travas de arquivo**: o SODOS não tem travas entre processos. `RLOCK`/`FLOCK` e a
  abertura exclusiva sempre dão certo; dois programas abertos no mesmo DBF não se
  protegem um do outro.
- **Sem rede e sem serial**: `hb_socket*` está desligado (`HB_SOCKET_OFF`); as portas
  seriais não abrem.
- `CurDir()` devolve o caminho do SODOS (`D:\...`); o Harbour junta nomes com `/`, e o
  SODOS aceita os dois.
- Sem threads (`hbvmmt` não foi feito), sem mouse no GTSODOS, sem `hbmk2` e sem `contrib`.
- Um programa que espera tecla (`Inkey( 0 )`, `READ`) rodado pela API (`sh /d/WSL/SODOS
  PROG.EXE`) prende o WIN: rode com `command PROG.EXE`.

## Testes

Em `teste/`: `hello.prg`, `tela.prg` (cores, caixa, GET/READ, Inkey), `keys.prg` (códigos
das teclas) e `dbf.prg` (DBF, NTX, CDX, memo, PACK, macro, regex, zlib, MD5, JSON).
