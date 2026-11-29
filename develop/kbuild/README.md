# Kernel do SODOS compilado no próprio SODOS

As ferramentas ficam nesta pasta, e nada é instalado no `D:\SODOS\BIN`:

| Arquivo | O que é |
|---|---|
| `CC.EXE` | o cc com `-m64` (gen64: escreve NASM e chama o `NASM.EXE` desta pasta). Fonte: `src13/c_compiler/cc`. |
| `NASM.EXE` | NASM 3.02 compilado pelo cc (`develop/nasm`). |
| `KLD.EXE` | linker do kernel (`src13/c_compiler/link/kld.c`): faz o `kernel.elf`, o `kernel.bin` e o `kernel_multiboot.elf`, como o `ld` com o `linker.ld`. |

## Como rodar

```sh
python3 gen_bat.py      # na VM: KBUILD.BAT, KLD1.TXT e KLD2.TXT a partir do Makefile
sh /d/WSL/SODOS command /d/SOURCE/SODOS/develop/kbuild/KBUILD.BAT
```

A saída vai para `OUT\`: `KERNEL.ELF` (com `-q`, para o TROCA), `KERNEL.BIN` (o que o stage2 carrega) e `KERNELMB.ELF` (multiboot2, com as `.rela` ocultas como faz o `relaoculta`).

## O que foi conferido (29/11/2026)

- O `KERNEL.BIN` feito no SODOS é idêntico ao da VM com as mesmas ferramentas (cc + NASM 3.02 + kld). A imagem do multiboot também.
- Na VM, o `src13/c_compiler/tests64/regress.sh` confere:
  - os testes de linguagem, de asm inline e de `ms_abi`;
  - o bootstrap do cc;
  - os 97 fontes do kernel;
  - o layout de cada struct contra o gcc;
  - o `kld` contra o `ld`: imagem, símbolos e relocações iguais.
- **Falta bootar o kernel do cc.** Ele não é o kernel do gcc: o código é outro, sem `-O2`.

## Cuidados

- O build leva cerca de 25 minutos. Uns 18 são do NASM no `video/visual.c`: 3,3 MB de asm, com `-Ox`, e o NASM compilado pelo cc é cerca de 12 vezes mais lento que o do gcc.
- Enquanto o NASM roda (chamado pelo `system()` do CC), a API 8797 não responde. Só o `SERIAL.LOG` mostra o andamento: `[mod] exec/saiu`.
- O processador de `.BAT` recusa linha longa (268 caracteres não passou; 192 passou). Por isso os caminhos são relativos ao `src13` e o KLD lê as opções de `@arquivo`.
