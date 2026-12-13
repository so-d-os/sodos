# O bash do Claude Code como programa do Windows

O Claude Code precisa de um `bash.exe`. Até aqui ele era o `WSL.EXE` com outro
nome: cada comando ia para o Linux da VM do WSL (`wsl/README.md`). Isso exige a
VM de pé, a imagem do Debian e o 9p para ver o `D:`; quando qualquer um falha,
a ferramenta Bash fica sem enxergar os arquivos do SODOS.

Agora o `D:\WINE\BIN\bash.exe` pode ser um programa do Windows: o
[busybox-w32](https://github.com/rmyorston/busybox-w32), um EXE só com o `ash`
e uns 150 comandos (`ls`, `grep`, `sed`, `awk`, `find`, `tar`, `wget`...). O
`WINE.DLL` roda esse EXE como qualquer outro, no próprio SODOS, sem a VM.

```
sh wine/scripts/build-bash.sh      -> wine/build/bash/BASH.EXE   (MinGW-w64)
make instalar C=claude             -> D:\WINE\BIN\BASH.EXE
```

O `STARTUP.BAT` baixa o `BASH.EXE` da release `distribution`
(`tools/mkpacote.sh`); sem ele na release fica o `WSL.EXE`, como antes. O
`RODACLAUDE.BAT` não muda: o caminho do shell é o mesmo. Para voltar ao bash
da VM: `COPY D:\WSL.EXE D:\WINE\BIN\BASH.EXE`.

## O que muda para quem usa

| | bash do Windows (busybox-w32) | bash da VM (WSL.EXE) |
|---|---|---|
| Onde roda | no SODOS, pelo WINE | no Linux da VM |
| `D:\` | direto: `D:\X`, `D:/X` e `/d/X` | pelo 9p, em `/d` |
| Precisa de | só o `WINE.DLL` | `SET WSL=1`, imagem do Debian, rede no 1º uso |
| Programas do SODOS | roda direto (`/d/GIT.EXE`) | não roda |
| gcc, make, python3 | não tem: `D:/WSL.EXE exec "..."` | tem |
| Shell | `ash` (sem arrays, `shopt`, `[[ =~ ]]`) | bash 5 do GNU |

`sh /d/WSL/SODOS linha` (linha do prompt do SODOS) serve nos dois: no bash do
Windows o script grava a linha num `.BAT` e roda o `D:\BAT.EXE`.

## O que o WINE.DLL precisou

O busybox-w32 não tem `fork`: cada pipe, subshell, `$(...)` e comando externo é
um `_spawnve` do próprio EXE (`sh --fs <handle>`), que herda uma seção de
memória com o estado do shell e a tabela de descritores do CRT.

- **`_spawnv`/`_spawnve`/`_spawnvpe`/`_execve`** (`ucrt.c`): só existiam as
  versões `w`. O `spawn_w` agora passa ao filho os descritores como o CRT de
  verdade: 0, 1 e 2 pelo `hStd*` do `STARTUPINFO` (também os que o processo
  recebeu do pai dele; sem isso o neto de um shell com a saída num arquivo
  escrevia no console) e os de 3 em diante pelo `lpReserved2`, que o `us()` do
  filho lê. O shell abre o pipe no pai e faz o `_dup2` no filho.
- **Sem aspas a mais**: o CRT de verdade junta os argumentos do `_spawnv*`
  com espaços e não põe aspas; quem chama é que põe (o busybox põe). Com as
  aspas do `WINE.DLL` por cima, o `sh -c "echo x"` de dentro de um pipe chegava
  ao filho como uma palavra só ("echo x: not found"). As versões `_wspawnv*`
  ficaram como eram.
- **`__argv`, `__argc`, `_environ`, `_acmdln`, `_fmode`, `_commode`** por
  processo (`crt_proc_data`, `crt.c`; `tables.c` consulta antes das tabelas).
  Os dados do `WINE.DLL` são um só para todos os processos, e o busybox faz
  `__argv[0] = "cat"` antes de rodar um applet: caía no `argv` de outro bash
  que estava subindo, que então rodava `cat --fs ...` ("unknown option").
- **Caminhos `/d/x`** (`file.c wpath`): `\d\x` com a letra de uma unidade
  montada vira `D:\x`, como no Git Bash (o Claude Code escreve assim). Também
  `C:\d\x`, que é como o `cd` do busybox manda, quando a unidade não tem uma
  pasta `d`. O `pwd` lógico mostra `C:/d/WINE`; o `pwd -P`, que o Claude Code
  usa, mostra `D:/WINE`.
- **`CreateDirectory`** de pasta que existe (a raiz inclusive) devolve
  `ERROR_ALREADY_EXISTS`: o `mkdir -p` parava em `/`.
- **`FindFirstFile` numa pasta vazia** devolve `.` e `..`, como no Windows.
  Antes falhava, e o `opendir` do busybox tomava a pasta vazia por erro: `ls`,
  `find` e `rm -rf` paravam nela ("Function not implemented").
- **CRT**: `_vscprintf`, `_filbuf`/`_flsbuf` (o `getc`/`putc` do MinGW são
  macros), `putchar` pelo fd 1 de verdade (o do `crt.c` só escreve no console e
  o `\n` do `date` sumia num pipe), `_creat`, `_mktemp`, textos do `strerror`,
  `WSASocketA`.
- **`bash --version`** (`proc.c bash_route`, `bashbox.c`): o Claude Code confere
  o shell assim, com 1 s de prazo, e o `ash` não tem a opção. O `WINE.DLL`
  responde sem abrir o processo.
- **`TerminateProcess` do bash** (`proc.c wproc_terminate`): derruba também os
  filhos dele. O Claude Code encerra só o `bash.exe` (Esc, tempo esgotado); no
  Windows a árvore cai com o `taskkill`, que aqui não existe, e o `sleep 60`
  filho segurava o pipe da saída até o fim. O processo com o fim pedido de
  fora também não escreve mais (`raw_write`), para o shell não seguir ao
  comando seguinte nos 20 ms até a tarefa principal ver o pedido.

## Testes

No QEMU (`wine/scripts/qemu-test.sh -w`, com o desktop: sem o WIN os filhos
rodam aninhados e sem pipes), com o `BASH.EXE` em `D:\`:

```
command D:\BASH.EXE D:/BASHT.SH        wine/tests/basht.sh -> D:\BASHT.TXT
command D:\BASHPAR.EXE D:\BASH.EXE     wine/tests/bashpar.c -> D:\BASHPAR.TXT
```

O `basht.sh` passa por pipes de 2 e 3 estágios, subshells com pipe dentro de
pipe, `$(...)`, heredoc, redirecionamentos, `mkdir -p`, `cd /d/...`, `sed -i`,
`mktemp`, programas do SODOS (`HELLO.EXE`, `GIT.EXE`) e `bash --version`, e
termina com `BASHT OK`. O `BASHPAR` confere dois bash ao mesmo tempo e o
`TerminateProcess` (o comando morto some em milissegundos, sem saída).

Ainda não testado com o Claude Code de verdade (só com esses programas no
QEMU), nem o `D:/WSL.EXE exec` chamado de dentro do bash do Windows. O `wget`
para o próprio SODOS (127.0.0.1) não conecta.

No modo de desenvolvimento o WIN abre uma janela de saída por processo filho e
deixa aberta a de quem sai com código diferente de 0; em produção
(`syslog_production`) os filhos não abrem janela.
