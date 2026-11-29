# NASM 3.02 para o SODOS

`NASM.EXE` compilado com o cc do SODOS. Fonte oficial: nasm.us, `nasm-3.02.tar.gz` (licença BSD-2), em `dl/`.

## Como refazer

A fonte do NASM, os objetos e o `NASM.EXE` não vão para o git. Do zero, na VM:

```sh
cd /d/SOURCE/SODOS/develop/nasm
mkdir -p dl && curl -fL -o dl/nasm-3.02.tar.gz https://www.nasm.us/pub/nasm/releasebuilds/3.02/nasm-3.02.tar.gz
tar xzf dl/nasm-3.02.tar.gz
python3 split_insnsa.py nasm-3.02/x86 30
sh build.sh                     # tudo + link -> NASM.EXE
sh build.sh asm/eval            # um arquivo só
M64=1 LINUX=1 sh build.sh       # com cc -m64, ligado com a glibc: /tmp/nasm64-linux (teste do gen64)
```

O `build.sh` usa `src13/c_compiler/build/cc`, o mesmo código do `CC.EXE`, e grava os objetos em `obj/`.

## Mudanças no NASM

- `config.h` (copiado para `nasm-3.02/config/` pelo `build.sh`): escrito a mão, sem configure. Define `PATHSTYLE` como DOS, `OF_NO_MACHO32/64` porque o Mach-O usa campos de bits que o cc não tem, e não define `HAVE_STAT/FSTAT/ACCESS`, que faltam na LIBC.DLL.
- `x86/insnsa.c` (4 MB) estoura a memória do cc, tanto na VM quanto no SODOS. O `split_insnsa.py` divide o arquivo em `x86/sodos_insnsa_0..30.c` (30 partes: com 10, o `-m64` ainda estourava a VM), e as tabelas deixam de ser static. Rode o script de novo se trocar a versão do NASM.
- `output/outmacho.c` fica fora da lista.

## Mudanças no cc (src13/c_compiler/cc)

- `-std=c99`/`-std=c11`: modo C puro. `class`, `new`, `this`, `private`... voltam a ser nomes comuns. Sem a opção, o cc continua aceitando C++ em `.c`.
- Vários protótipos numa declaração: `static expr *a(void), *b(void);`.
- `_Static_assert(expr, "msg");` no topo do arquivo e em blocos.
- `inline` sem `extern` não gera símbolo externo (C99). Antes, as funções inline de header ficavam duplicadas no link.

## Teste

`teste/KASM.BAT` monta os `.asm` do kernel com o NASM.EXE no SODOS. Rode com `command`, nunca com `>`. Em `teste/K` ficam os resultados do SODOS e em `teste/R` os do nasm 2.16 da VM. Código, relocações e dados são iguais nos 9 arquivos. Os `-f bin` (`boot.bin`, `ap_tramp.bin`) são idênticos byte a byte.
