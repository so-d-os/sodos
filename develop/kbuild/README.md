# Kernel do SODOS compilado no próprio SODOS

As ferramentas ficam nesta pasta, e nada é instalado no `D:\SODOS\BIN`. Os `.EXE` não vão para o git:

| Arquivo | O que é |
|---|---|
| `CC.EXE` | o cc com `-m64` (gen64: escreve NASM e chama o `NASM.EXE` desta pasta). Fonte: `src13/c_compiler/cc`. |
| `NASM.EXE` | NASM 3.02 compilado pelo cc (`develop/nasm`). |
| `KLD.EXE` | linker do kernel (`src13/c_compiler/link/kld.c`): faz o `kernel.elf`, o `kernel.bin` e o `kernel_multiboot.elf`, como o `ld` com o `linker.ld`. |
| `BUILDNUM.EXE` | soma 1 ao `src13\kernel\BUILD` e grava o `kernel\version.h` (o `tools/mkversion.sh --kernel` do SODOS). Fonte: `BUILDNUM.C`. |

## Fazer as ferramentas (na VM)

```sh
cd /d/SOURCE/SODOS/src13/c_compiler
make build/cc out/CC.EXE                       # cc da VM e CC.EXE
build/cc -c link/kld.c -o build/kld.obj
build/link /out:out/KLD.EXE out/CRT0.OBJ build/kld.obj out/LIBC.DLL out/KERNEL.IMP
build/cc -c ../../develop/kbuild/BUILDNUM.C -o build/buildnum.obj
build/link /out:../../develop/kbuild/BUILDNUM.EXE out/CRT0.OBJ build/buildnum.obj out/LIBC.DLL out/KERNEL.IMP
cp out/CC.EXE out/KLD.EXE ../../develop/kbuild/
```

O `NASM.EXE` sai do `develop/nasm` (veja o `README.md` de lá: baixa o NASM 3.02 e roda `sh build.sh`); copie-o para esta pasta.

## Como rodar

```sh
python3 gen_bat.py      # na VM: KBUILD.BAT, KLD1.TXT e KLD2.TXT a partir do Makefile
sh /d/WSL/SODOS command /d/SOURCE/SODOS/develop/kbuild/KBUILD.BAT
```

A saída vai para `OUT\`: `KERNEL.ELF` (com `-q`), `KERNEL.BIN` (o que o stage2 carrega) e `KERNELMB.ELF` (multiboot2, com as `.rela` ocultas como faz o `relaoculta`). Para `TROCA KERNEL` e para o `D:\BOOT`, use o `KERNELMB.ELF`.

## Símbolos para o TROCA

O TROCA mede cada variável pelo tamanho no `.symtab` e chaveia as `static` por "arquivo:nome". Para o kernel do cc casar com o do gcc:

- o gen64 declara tipo e tamanho de cada função e variável (`global f:function (f.Lfim - f)`, `static v:data N`);
- o cc grava no `STT_FILE` do `.o` o nome do fonte (`kernel.c`), não o do `.asm` temporário;
- as `static` de função se chamam `nome.N`, como no gcc;
- o `KBUILD.BAT` passa os `.asm` com `/` (`kernel/modrun.asm`), como o `make`.

Diferença que fica: o cc põe as tabelas `const` no `.data`, e o gcc no `.rodata`. Numa troca de um kernel do gcc para um do cc, elas viram variáveis novas, com o conteúdo do ELF.

## O que foi conferido

- 29/11/2026: o `KERNEL.BIN` feito no SODOS é idêntico ao da VM com as mesmas ferramentas (cc + NASM 3.02 + kld). Na VM, o `src13/c_compiler/tests64/regress.sh` confere os testes de linguagem, de asm inline e de `ms_abi`, o bootstrap do cc, os fontes do kernel, o layout de cada struct contra o gcc e o `kld` contra o `ld`.
- 30/11/2026: o kernel do cc boota no QEMU (TCG, sem KVM): chega ao shell, o `ver` funciona e o `visual` entra no modo gráfico com a mesma tela do kernel do gcc. Imagem de teste: `sh mkimg.sh KERNEL.ELF KERNEL.BIN os.img` (pede `make app.bin sodos.pak` no `src13`).

## Cuidados

- O build leva uns 6 minutos e meio num Ryzen de 8 núcleos (no notebook, 25). O mais lento é o NASM no `video/visual.c`: uns 3 minutos para 1,8 MB de asm.
- O CC e o NASM rodam dentro do mundo do SODOS, na CPU0, que também lê o teclado e desenha o WIN. A `LIBC.DLL` cede a vez ao WIN a cada 20 ms (`__so_coop` no `malloc`, `free` e nas funções de arquivo), então o desktop, o mouse e a API 8797 continuam respondendo, e a janela do Command mostra `[n/106] arquivo`. Com uma `LIBC.DLL` de antes de 30/11/2026, tudo congela enquanto o NASM roda, e teclas nessa hora fazem o guarda acusar travamento.
- `smp run N` não ajuda: ele leva o mundo inteiro para a CPU N.
- Para pôr o kernel no ar: `TROCA KERNEL D:\TEMP\KRN.ELF /F /P:5` (copie o `OUT\KERNELMB.ELF` antes). Se os testes do `utils/testkernel.c` passam, ele vira o `D:\BOOT\KERNEL.ELF`.
- O processador de `.BAT` recusa linha longa (268 caracteres não passou; 192 passou). Por isso os caminhos são relativos ao `src13`, e o KLD lê as opções de `@arquivo`.
