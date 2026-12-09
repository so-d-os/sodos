# WinHTTP com HTTPS no WINE (plano)

Motivo: o `OfficeSetup.exe` (bootstrapper do Office Click-to-Run, 32 bits)
baixa a configuração e o Office por WinHTTP com HTTPS. Hoje o WINE só tem
`WinHttpOpen`, `WinHttpCloseHandle` e as funções de proxy (`misc.c`). O resto
vira stub que devolve 0, e o SODOS não tem TLS para programas do Windows.
O mesmo motor serve depois ao WinINet e ao SChannel (.NET `HttpClient`,
curl com schannel, WhatsApp Desktop).

## O que já existe

| Peça | Onde | Serve para |
|---|---|---|
| Cliente TLS 1.3 + 1.2 | `c_compiler/tls` (TLS.DLL do navegador) | motor do HTTPS |
| SHA-256/384, HMAC, HKDF, AES-128-GCM, X25519 | `tls/crypto.c` | cifras |
| P-256 (p256-m), P-384, RSA PKCS#1 e PSS | `tls/p256-m.c`, `tls/p384.c`, `tls/x509.c` | troca de chaves e assinaturas |
| Cadeia X.509, nome do host | `tls/x509.c` | conferência do certificado |
| Raízes | `tls/roots.c` (embutidas) e `D:\SODOS\CACERT.PEM` (loja ROOT do `crypt.c`) | confiança |
| Soquetes TCP sem bloqueio | `wine/dll/net.c` sobre `k_sock_*` | transporte |
| inflate | `wine/dll/zip.c` | `Content-Encoding: gzip/deflate` |
| `WINE_NOVERIFY` / `WINE_TLS_NOVERIFY` | `sig.c`, `crypt.c` | pular a conferência, escolha explícita |

Limites do cliente TLS atual, para uso dentro do WINE:

1. **Estado global** (`static T`, `cert_msg`, `sec_label`): uma conexão por
   vez. No WINE as variáveis estáticas do WINE.DLL são **compartilhadas por
   todos os processos**, então isso não pode ficar assim.
2. **Transporte fixo** em `k_tcp_*`, a conexão única do kernel. O WINE usa
   `k_sock_*`.
3. Usa `malloc`/`realloc`/`snprintf` da libc. No WINE.DLL o malloc da libc
   guarda estado num static compartilhado (o mshtml troca por `wbr_malloc`).
4. Cache das raízes em `x509.c` (`root_key[160]`) é static; com raízes vindas
   do heap de um processo ficaria pendurado quando ele sai.
5. Cifras: só `TLS_AES_128_GCM_SHA256` (1.3) e `ECDHE-{ECDSA,RSA}-AES128-GCM-SHA256`
   (1.2). Cobre os servidores grandes (é a cifra obrigatória do 1.3), mas não
   `AES_256_GCM_SHA384` nem ChaCha20.
6. Entropia: `k_random` mistura só TSC e PIT. Fraco para chaves de sessão.

O OfficeSetup abre o WinHTTP com `WINHTTP_FLAG_ASYNC` (testa o bit 28 das
flags antes do `WinHttpOpen`) e registra `WinHttpSetStatusCallback` em três
lugares: o modo assíncrono é obrigatório. Ele importa 20 funções do WinHTTP
(carga atrasada): Open, Connect, OpenRequest, AddRequestHeaders, SendRequest,
WriteData, ReceiveResponse, QueryHeaders, QueryDataAvailable, ReadData,
SetOption (32 chamadas), QueryOption, SetTimeouts, SetCredentials,
QueryAuthSchemes, SetStatusCallback, GetProxyForUrl,
GetIEProxyConfigForCurrentUser, CrackUrl e CloseHandle.

## Decisão: reaproveitar o TLS do SODOS, um fonte só

Não trazer BearSSL nem mbedTLS. O `c_compiler/tls` já fala TLS 1.3, confere
certificado e está em uso. Ele passa a ser uma biblioteca **reentrante**,
compilada em três lugares a partir do mesmo fonte:

- TLS.DLL (navegador do SODOS), como hoje, pelo `cc`;
- WINE.DLL x64 (`build/`) e WINE32 (`build32/`), pelo gcc, como o `BRSRC` do
  navegador já é.

Fica dentro do WINE.DLL, não numa DLL PE em `SYSTEM32`: `winhttp`, `wininet`
e `secur32` já são DLLs embutidas, o mesmo código precisa de x64 e i386, e o
zig (que faz as DLLs PE) não está na VM agora.

## Etapas

### 1. Motor TLS reentrante (`c_compiler/tls`)

**Feita em 09/12/2026.** `struct tls_conn` em `tls.c`, `x509_store` em
`x509.c`, `tlsport.h` para a memória, `tls_random` com RDSEED/RDRAND (só no
gcc) e barreira no `aes_ready` do `crypto.c`. A API antiga virou um embrulho
de uma conexão global e não mudou para quem chama. No WINE compile com
`-DTLS_PORT_EXTERN -DTLS_NO_KTCP -DTLS_NO_BUILTIN_ROOTS` (já conferido com
gcc `-m64` e `-m32`, sem avisos novos). Teste: `examples/tlsmulti.c`
(`TLSMULTI.EXE`), que abre várias conexões sobre `k_sock_*` ao mesmo tempo:
quatro em TLS 1.3 em paralelo, TLS 1.2 puro (`tls-v1-2.badssl.com:1012`), ECDSA
P-256 e RSA 4096 conferidos; vencido, nome errado e autoassinado saem como
"NAO verificado" com o motivo. `HTTPS.EXE` (API antiga) continua igual. O
programa acha a TLS.DLL na pasta atual antes de `D:\`, não na pasta do EXE.

- `struct tls_conn` com tudo o que hoje é static (registros, chaves,
  transcript, certificado, mensagens de erro). Interface nova:
  `tls_new(host, io_send, io_recv, user)`, `tls_handshake`, `tls_write`,
  `tls_read`, `tls_free`, `tls_conn_error`, `tls_conn_cert_ok` e
  `tls_peer_cert(der, len)`, que entrega a folha para o
  `WINHTTP_OPTION_SERVER_CERT_CONTEXT`.
- A API antiga (`tls_connect`/`tls_send`/... sobre `k_tcp_*`) continua como
  embrulho de uma conexão global, para a TLS.DLL e o navegador não mudarem.
- `TLS_MALLOC`/`TLS_REALLOC`/`TLS_FREE` e um formatador pequeno no lugar do
  `snprintf`: no WINE apontam para o heap do processo.
- Raízes por função (`tls_roots_fn`): a TLS.DLL usa `roots.c`, o WINE usa a
  loja ROOT do `crypt.c` (CACERT.PEM; o roots.c não entra no WINE.DLL, que
  ficaria ~2×450 KB maior). O cache de chaves das raízes vai para o processo
  (ou é montado uma vez com trava em memória compartilhada que não some).
- Entropia: `RDSEED`/`RDRAND` (os Ryzen têm), misturados com `k_random`, num
  HMAC-DRBG por conexão. O mesmo gerador passa a atender `ProcessPrng`,
  `BCryptGenRandom`, `CryptGenRandom` e `rand_s`.
- Testar a TLS.DLL do navegador depois da mudança (a mesma lista de sites).

### 2. WinHTTP síncrono (`wine/dll/winhttp.c`, x64 e i386)

**Feita em 09/12/2026.** `winhttp.c` (API) e `wtls.c` (heap do processo,
raízes do CACERT.PEM por processo em `wproc.tls_roots`, TCP sobre
`k_sock_*`); o motor TLS entra pelo Makefile (`TLSSRC`, `build/tls_*.o` e
`build32/tls_*.o`); `OBJ_HTTP` novo no `obj.c`; o `crypt.c` ganhou
`wcacert_each`. Testado com `tests/whttp.c` (WHTTP64/WHTTP32.EXE, feitos pelo
`tests/build-pe.sh`): HTTPS com `chunked`, keep-alive (2ª volta 26 ms contra
260), redirecionamento `http://microsoft.com` → `https://www.microsoft.com`,
337 KB idênticos ao `curl`, TLS 1.2 puro, certificado vencido/nome
errado/autoassinado recusados com 12175 e aceitos com `SECURITY_FLAG_IGNORE_*`.

Decisões e achados:
- O WinHTTP obedece só ao `WINE_TLS_NOVERIFY`. O `WINE_NOVERIFY` está ligado
  no AUTOEXEC para o sistema todo (assinaturas do `sig.c`/`crypt.c`, que não
  têm como conferir) e desligaria o HTTPS de todo programa.
- `WinHttpSendRequest` com `dwContext = 0` mantém o contexto do
  `CONTEXT_VALUE` (o OfficeSetup depende disso; o callback dele usa o
  contexto como ponteiro).
- Sessão com `WINHTTP_FLAG_ASYNC` não recebe notificação nenhuma até a
  etapa 3. Com `WINEDEBUG` cada callback vai para a serial (status, tipo,
  contexto).
- O OfficeSetup.exe usa sessão síncrona com callback; com o WinHTTP novo ele
  conecta, abre o splash e para na mesma `OException` do registro de antes
  (não era a rede).

Sai do `misc.c`. Objetos: sessão → conexão (host, porta) → pedido.

- `WinHttpCrackUrl`, `Open`, `Connect`, `OpenRequest` (verbo, caminho,
  `WINHTTP_FLAG_SECURE`), `AddRequestHeaders` (ADD, REPLACE, COALESCE).
- `SendRequest`: resolve o nome (o `GetAddrInfoW` do `net.c`), conecta,
  TLS se seguro, manda a linha e os cabeçalhos (Host, User-Agent da sessão,
  Content-Length) e o corpo opcional; `WriteData` para corpo em partes.
- `ReceiveResponse`: lê a linha de status e os cabeçalhos; segue
  redirecionamentos (301/302/303/307/308, conforme
  `WINHTTP_OPTION_REDIRECT_POLICY`).
- `QueryHeaders`: `STATUS_CODE`, `STATUS_TEXT`, `CONTENT_LENGTH`,
  `CONTENT_TYPE`, `RAW_HEADERS(_CRLF)`, `CUSTOM` por nome, com os
  modificadores `FLAG_NUMBER` e `FLAG_SYSTEMTIME`, índice e
  `ERROR_INSUFFICIENT_BUFFER` com o tamanho.
- `QueryDataAvailable`/`ReadData`: Content-Length, `chunked` e fim por
  fechamento; gzip/deflate pelo `zip.c` quando `WINHTTP_OPTION_DECOMPRESSION`
  pede.
- Conexão reaproveitada (keep-alive) por host:porta:seguro dentro da sessão.
- `SetTimeouts` e as opções (`SetOption`/`QueryOption`): timeouts,
  `CONTEXT_VALUE`, `USER_AGENT`, `SECURITY_FLAGS` (ignorar erro de
  certificado), `DISABLE_FEATURE`, `SECURE_PROTOCOLS`, `ENABLE_HTTP_PROTOCOL`
  (responde só HTTP/1.1), `SERVER_CERT_CONTEXT` (pelo `crypt.c`). Opção
  desconhecida: aceita e registra uma vez na serial.
- Erros do jeito do Windows: 12002 (tempo esgotado), 12007 (nome não
  resolvido), 12029 (não conectou), 12030 (conexão caiu), 12175 (falha de
  segurança, com `WINHTTP_CALLBACK_STATUS_FLAG_*` do motivo), 12152 (resposta
  inválida).
- Sem proxy (como hoje). `QueryAuthSchemes`/`SetCredentials`: sem esquemas.

### 3. WinHTTP assíncrono

- Com `WINHTTP_FLAG_ASYNC`, cada pedido tem uma fila e uma thread de trabalho
  do WINE (com TEB, criada como o `CreateThread`). `SendRequest`,
  `ReceiveResponse`, `QueryDataAvailable`, `ReadData` e `WriteData` voltam
  TRUE na hora e a thread faz o trabalho.
- Callbacks na ordem do Windows, filtrados pela máscara do
  `SetStatusCallback`: `SENDREQUEST_COMPLETE`, `HEADERS_AVAILABLE`,
  `DATA_AVAILABLE`, `READ_COMPLETE`, `WRITE_COMPLETE`, `REQUEST_ERROR`
  (`WINHTTP_ASYNC_RESULT`), `SECURE_FAILURE` e `HANDLE_CLOSING` (sempre o
  último, depois do `CloseHandle`). As intermediárias (resolvendo, conectando,
  enviando) só se a máscara pedir.
- Callback com o `dwContext` do `CONTEXT_VALUE`; no WINE32 a chamada é
  stdcall de 32 bits, feita da própria thread de trabalho (que já roda no
  modo compatibilidade).
- `CloseHandle` com operação pendente: cancela, espera a thread, manda
  `HANDLE_CLOSING`.

### 4. OfficeSetup de ponta a ponta

- Rodar com `D:\TEMP\OFFTEST.BAT` (log `WINE32LOG` em arquivo). Os pedidos
  que hoje falham já aparecem antes da janela (config16 do
  `officeclient.microsoft.com`). A `OException` do registro
  (`HKLM\...\Office\15.0\ClickToRun`) pode ser consequência dessa falha de
  rede: conferir antes de investigar à parte.
- O que vier depois (CDN `officecdn.microsoft.com`, telemetria, o
  `OfficeClickToRun.exe` de 64 bits como serviço `ClickToRunSvc`) entra como
  etapa nova. Serviços (SCM) e agendador de tarefas não fazem parte deste
  plano.
- Desempenho: o Office tem alguns GB. Medir MB/s do AES-GCM em C; se for
  pouco, AES-NI e PCLMULQDQ no `crypto.c`.

### 5. Depois, com o mesmo motor

- **WinINet** (`InternetOpenUrlW`, `HttpOpenRequest`, `HttpSendRequest`,
  `InternetReadFile`...): hoje responde "sem rede". Mesmo núcleo HTTP do
  `winhttp.c`.
- **SChannel/SSPI** (`AcquireCredentialsHandleW`, `InitializeSecurityContextW`,
  `EncryptMessage`, `DecryptMessage`, `QueryContextAttributesW`): o SSPI
  troca bytes por buffers, não por soquete. O motor roda numa thread
  auxiliar, e `io_send`/`io_recv` viram filas que cada chamada do SSPI
  alimenta e esvazia. Assim o motor não precisa virar máquina de estados.
  Serve ao `HttpClient`/`SslStream` do .NET (WhatsApp Desktop).
- **Assinaturas**: o RSA/ECDSA do `x509.c` permite conferir Authenticode de
  verdade no `sig.c` (`WinVerifyTrust`, `CryptQueryObject`) e levar o `sig.c`
  ao WINE32, onde hoje ele não entra.
- Cifras extras se algum servidor recusar: `TLS_AES_256_GCM_SHA384` e
  ChaCha20-Poly1305.

## Testes

- Programa de teste por etapa em `wine/tests` (precisa do zig de volta na
  VM, `ZIG=` no Makefile) ou o próprio OfficeSetup.
- Servidores: um que só fala 1.3, um 1.2 com RSA, um 1.2 com ECDSA, resposta
  `chunked`, gzip, redirecionamento, arquivo grande (checar o tamanho e o
  hash).
- Certificado ruim (vencido, nome errado, autoassinado; badssl.com): falha
  com 12175, e passa com `SECURITY_FLAGS` de ignorar ou `WINE_TLS_NOVERIFY=1`.
- Navegador do SODOS e TLS.DLL continuam abrindo os mesmos sites.
- Vários processos ao mesmo tempo (o estado não pode vazar entre eles).
