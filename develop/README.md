# develop — ferramentas que rodam em qualquer versão do SODOS

Esta pasta fica fora do `src13/` de propósito. O `src13/` é uma versão do sistema (kernel, drivers, libc, compilador, desktop). O que está aqui não pertence a nenhuma versão: são programas que compilam e rodam no SODOS de hoje, no de amanhã e, sempre que der, nos anteriores.

Cabem aqui:

- **Ferramentas de desenvolvimento**, como o `make` (port do pdpmake) e outras do mesmo tipo.
- **Sistemas experimentais**: programas e protótipos que ainda não sabemos se vão para o sistema, e que é bom testar em várias versões sem mexer no `src13/`.

Fica de fora tudo o que depende de uma versão específica (kernel, drivers, DLLs do sistema, o próprio `cc`). Isso continua em `src13/`.

## O que tem hoje

| Pasta | O que é | No disco |
|---|---|---|
| `make/` | `MAKE.EXE`, port do [pdpmake](https://github.com/rmyorston/pdpmake) (domínio público). As receitas rodam no prompt do SODOS. Veja `make/LEIA.TXT`. | fontes em `D:\DEVELOP\MAKE`, `MAKE.EXE` na raiz do `D:` |
| `CURL/` | `CURL.EXE`, cliente HTTP/HTTPS no estilo do curl (escrito para o SODOS, não é port), pela `TLS.DLL`: GET, HEAD, POST, `-o`/`-O`, `-L`, `-H`. Veja `CURL/LEIA.TXT`. | fontes em `D:\DEVELOP\CURL`, `CURL.EXE` na raiz do `D:` |
| `PANEL/` | `PANEL.EXE`, painel de IA docado na lateral direita do WIN: chat com a API DeepSeek no formato OpenAI, bolhas, streaming, rolagem, sessões salvas em `SESSOES\*.SES` e anexos de arquivo/pasta. Lê o mesmo `AGENT.CFG` do `AGENT`/`AIPANEL` e usa o `c_compiler/agent/ai_client.c`. Veja `PANEL/LEIA.TXT`. | fontes em `D:\DEVELOP\PANEL`, `PANEL.EXE` na raiz do `D:` |
| `DISCO/` | Utilitários de disco, só leitura: `PCILS.EXE` (controladores NVMe/SATA/USB no PCI) e `GPTLS.EXE` (partições de todos os SSDs NVMe e o sistema de arquivos de cada uma: ext4, NTFS, FAT, swap e hibernação). Os números que o `GPTLS` mostra são os do `-b` do `WSL.EXE`, que liga uma partição ext4 à VM; o caminho inteiro e os riscos estão em `src13/docs/DISCOS.md`. Veja `DISCO/LEIA.TXT`. | fontes em `D:\DEVELOP\DISCO`, os `.EXE` na raiz do `D:` |

| `guardian/` | `GUARDIAN.EXE`, vigia a memória (arena baixa, HIMEM, memória de cada programa do WINE) e grava uma linha a cada 10 s em `D:\LOG\GUARDIAN\AAAAMMDD-HHMMSS.LOG`, uma por execução; `D:\LOG\GUARDIAN.LOG` é o índice e diz se a execução anterior terminou com REBOOT/DESLIGA ou travou. O `AUTOEXEC.BAT` o abre com `WIN D:\GUARDIAN.EXE`. Veja `guardian/LEIA.TXT`. | fontes em `D:\DEVELOP\GUARDIAN`, `GUARDIAN.EXE` na raiz do `D:` |
| `RECVID/` | `RECVID.EXE`, gravador de vídeo: a tela, uma janela ou a webcam, com o microfone, em AVI (MJPEG + PCM). Um fonte por parte: `RECTELA.C`, `RECWEBCM.C`, `RECAUDIO.C`, `RECVIDEO.C` (o AVI), `JPEG.C`. Veja `RECVID/LEIA.TXT`. | fontes em `D:\DEVELOP\RECVID`, `RECVID.EXE` na raiz do `D:` |
| `FFMPEG/` | O FFmpeg compartilhado pelos programas: `LINUX/BUILD.SH` compila ffmpeg e ffprobe estáticos (com x264) para o Linux do WSL, e `LINUX/AVI2MP4.SH` converte o AVI do RECVID em MP4. O `LEIA.TXT` mostra os três FFmpeg do repositório e o plano para o nativo. | scripts em `D:\DEVELOP\FFMPEG` |
| `chkdisk/` | `CHKDISK.EXE`, verificador de volumes FAT12/16/32, só leitura: o `D:`, uma partição de SSD NVMe (`CHKDISK NVME d p`) ou uma imagem. Lista boot/FSInfo errados, cópias da FAT diferentes, clusters cruzados, cadeias em laço ou perdidas, tamanho que não bate com a cadeia, nomes e nomes longos quebrados, `.`/`..` errados; `/V` lê todos os clusters em uso. O `/F` (correção) ainda só mostra o que faria. Veja `chkdisk/LEIA.TXT`. | fontes em `D:\DEVELOP\CHKDISK`, `CHKDISK.EXE` na raiz do `D:` |
| `SPART/` | `SPART.EXE`, particionador e montador no padrão de telas do `TOP`: todos os SSDs NVMe numa lista só, com mapa; monta NTFS/FAT32 (só leitura), cria/apaga/renomeia partições GPT em memória e grava com `F9` (quando o kernel tiver `k_nvme_disk_write`). Veja `SPART/LEIA.TXT`. | fontes em `D:\DEVELOP\SPART` |

## Regras para um programa ficar aqui

1. **Só a interface pública.** Use apenas os headers do `cc` (`src13/c_compiler/include`, que vão para `D:\`), a `LIBC.DLL`, a `POSIX.DLL` e o que o `KERNEL.IMP` exporta. Nada de incluir headers do kernel nem chamar funções internas: elas mudam de uma versão para outra.
2. **Compila dentro do SODOS.** Cada pasta tem um `BUILD.BAT` que compila só com o `cc`, para a primeira vez ou para quando ainda não existe `MAKE.EXE`, e um `MAKEFILE` para o `make` recompilar só o que mudou. Os dois acham headers e DLLs em `D:\` e, sem `D:` (no notebook), em `U:\INCLUDE` e `U:\`, como o `make/BUILD.BAT` faz.
3. **Nomes 8.3.** Nomes longos na FAT só existem nas versões mais novas. Para a pasta funcionar em qualquer uma, use nomes como `MAIN.C` e `LEIA.TXT`. No disco os nomes ficam em maiúsculas.
4. **Texto sem acento nos arquivos que vão para o disco** (`LEIA.TXT`, `.BAT`, comentários), como já fazem os do `make`. Assim o texto não depende de como cada versão mostra o que não é ASCII. Este README fica só no repositório, por isso pode ter acento.
5. **Falta de recurso não pode derrubar o programa.** Se ele usar algo que só as versões novas têm, teste antes de usar e mostre uma mensagem clara quando não tiver.
6. **Um `LEIA.TXT` por pasta**, dizendo de onde veio o código (se for port), a licença, como compilar e as diferenças para o original.

## Como uma ferramenta chega ao disco

Duas entradas buscam os fontes aqui com caminho relativo:

- `install/componentes/src.lst`: as linhas `copia develop/<nome>/... D:\DEVELOP\<NOME>\`, que levam os fontes, o `BUILD.BAT`, o `MAKEFILE` e o `LEIA.TXT` (em maiúsculas) para o disco.
- `src13/c_compiler/Makefile`: a regra que compila o `.EXE` no Linux (por exemplo `MAKE_DIR = ../../develop/make` e `CURL_DIR = ../../develop/CURL`), na lista do `all`. O `.EXE` vai para `c_compiler/out/` e de lá, pelo `programas.lst`, para a raiz do `D:`.

Para uma ferramenta nova, crie `develop/<nome>/` e acrescente essas duas entradas, seguindo o modelo do `make` ou do `CURL`.

Compilar e testar o `make` no Linux, a partir de `src13/`:

```bash
make -C c_compiler out/MAKE.EXE
```

```bash
make -C c_compiler maketest
```

Dentro do SODOS:

```
cd \develop\make
build
```

Depois da primeira vez, `make` basta.
