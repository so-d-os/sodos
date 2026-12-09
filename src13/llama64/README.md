# LLAMA64: o llama.cpp no SODOS

O `LLAMA64.EXE` é o [llama.cpp](https://github.com/ggml-org/llama.cpp) 1.1.1 (commit 1579b02) compilado como
programa de 64 bits do SODOS. Roda qualquer GGUF que essa versão conhece, em várias CPUs, com AVX2. O
`LLAMA.EXE` antigo (`c_compiler/llama`) continua existindo: é de 32 bits, só conhece llama e qwen2 e usa uma CPU.

```
D:\UTILS\LLAMA64\QWEN.BAT                       chat com o Qwen4-35B-A3B
D:\UTILS\LLAMA64\LLAMA64.EXE MODELO.GGUF        chat com outro modelo
LLAMA64                                         mostra as opções
```

No chat, ESC interrompe a resposta, `/reset` limpa a conversa, `/pensar off|low|high|xhigh` muda o quanto o
Qwen4 pensa (o padrão é `low`) e `/sair` termina.

## Como compilar

Na VM do WSL, com o ext4 em `/mnt/linux` (veja `docs/DISCOS.md`):

```sh
bash src13/llama64/runtime.sh    # libc++ com exceções
bash src13/llama64/build.sh      # llama.cpp e o link; sai em /mnt/linux/sodos-build/llama/out
```

As fontes e os objetos ficam em `/mnt/linux/sodos-build/llama` (`LLAMA_WORK` muda):

| Pasta | O que tem |
|---|---|
| `llama.cpp/` | `git clone --depth 1 -b v1.1.1 https://github.com/ggml-org/llama.cpp` |
| `sdk/` | cópia dos headers e objetos do port do Firefox (`firefox/sodos`, `c_compiler`) e as fontes `libcxx`, `libcxxabi` e `libunwind` 18.1.8 do LLVM |
| `obj/`, `out/` | o que sai do build |

O compilador é o gcc 13 do port do Firefox (`/mnt/linux/sodos-build/home/ffsrc/gcc-13`).

## O que foi preciso

- **Exceções do C++.** O port do Firefox é `-fno-exceptions`. Aqui a libc++ é recompilada com exceções e ganha
  o libc++abi e o libunwind do LLVM, no modo "bare metal": o `link.sh` gera um script do `ld` com os símbolos
  `__eh_frame_start` e `__eh_frame_hdr_start` que ele procura. `t_exc.cpp` testa exceções, RTTI, threads e TLS.
- **Memória.** Blocos grandes saem do `k_hmalloc` (acima de 4 GB, dentro do `SET HIMEM`). Os pesos vão em
  blocos de até 2 GB, para não pedir 24 GB contíguos.
- **Imports.** O `link.sh` só importa os `k_*` usados: o programa abre em kernels que não têm os outros.
- **A thread principal não calcula.** Ela é do WIN (CPU0) e só cuida do teclado e da tela. O padrão é usar
  CPUs - 2 threads: ficam de fora a CPU0 e a última, que é da VM do WSL.
- **`sodos_default_env` desligada.** Essa rotina do port prepara o perfil do Firefox na partida e pode apagar
  um perfil no Z:. O `runtime.sh` a tira da cópia que o LLAMA64 usa.

As mudanças no llama.cpp estão no `adapta.py`; o `src/llama-mmap.cpp` é trocado pelo `llama_mmap_sodos.cpp`.

## Modelos grandes: o mapa do ext4

Um modelo de 36 GB não cabe no D: (FAT32, 32 GB, 4 GB por arquivo). Ele fica no ext4 do outro SSD, e o D:
guarda só um **mapa**: um arquivo de texto com os setores do modelo, que o LLAMA64 lê com `k_nvme_disk_read`
(só leitura). Não precisa da VM ligada.

```sh
# no Linux da VM
python3 src13/llama64/mapa.py MODELO-00001-of-00002.gguf /d/UTILS/LLAMA64/NOME-00001-of-00002.gguf
```

O mapa termina em `.gguf` porque o llama.cpp acha as outras partes pelo nome. Se o arquivo for baixado de novo
ou movido no Linux, gere o mapa outra vez; o LLAMA64 confere CRCs e se recusa a abrir um mapa velho.

A tabela de n-grams do Qwen4 (11,5 GB) não vai para a RAM: o `get_rows` do ggml lê do SSD só as linhas de cada
token (`sodos_lazy_*` em `sodos_vf.cpp`).
