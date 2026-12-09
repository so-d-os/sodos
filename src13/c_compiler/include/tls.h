/* tls.h - cliente TLS 1.3 e 1.2 (TLS.DLL e WINE.DLL).
 * 1.3: TLS_AES_128_GCM_SHA256. 1.2 (servidor sem 1.3): ECDHE-ECDSA/RSA-
 * AES128-GCM-SHA256. Grupos x25519 e secp256r1.
 * O certificado e conferido (nome, cadeia, assinatura). tls_cert_ok diz
 * se conferiu; tls_security e o texto curto para a barra de status.
 *
 * Duas interfaces:
 *  - a antiga (tls_connect...): uma conexao por vez, sobre k_tcp_*, raizes
 *    embutidas (roots.c). Navegador, wget, agent.
 *  - a reentrante (tls_new...): quantas conexoes quiser, o transporte vem de
 *    quem chama (soquete do WINE, fila do SSPI) e as raizes tambem. */
#ifndef _TLS_H
#define _TLS_H

/* ---------- interface antiga ---------- */
/* 0 = ok; <0 = erro (veja tls_error) */
int tls_connect(const char* host, int port);
/* devolve len ou -1 */
int tls_send(const void* data, int len);
/* devolve bytes lidos, 0 quando o servidor fecha, -1 em erro */
int tls_recv(void* data, int cap);
void tls_close(void);
const char* tls_error(void);
/* 1 se o certificado desta conexao foi conferido */
int tls_cert_ok(void);
/* "HTTPS" ou "HTTPS, certificado NAO verificado: ..." */
const char* tls_security(void);

/* ---------- interface reentrante ---------- */
typedef struct tls_conn tls_conn;
typedef struct x509_store x509_store;

/* Transporte de quem chama.
 * send: manda len bytes inteiros; devolve len, -1 erro, -3 interrompido.
 * recv: le ate cap bytes, esperando se nao ha nada; devolve >0 lidos,
 *       0 o outro lado fechou, -1 erro ou tempo esgotado, -3 interrompido. */
typedef int (*tls_send_fn)(void* user, const void* data, int len);
typedef int (*tls_recv_fn)(void* user, void* data, int cap);

/* roots NULL: nenhuma raiz, o certificado sempre sai "nao verificado". */
tls_conn* tls_new(const char* host, tls_send_fn send, tls_recv_fn recv, void* user,
                  const x509_store* roots);
/* 0 = ok; -1 erro; -3 interrompido */
int tls_handshake(tls_conn* c);
/* devolve len, -1 erro, -3 interrompido */
int tls_write(tls_conn* c, const void* data, int len);
/* >0 lidos, 0 fim (close_notify ou conexao fechada), -1 erro, -3 interrompido */
int tls_read(tls_conn* c, void* data, int cap);
/* bytes ja decifrados esperando um tls_read (sem tocar no transporte) */
int tls_pending(const tls_conn* c);
/* manda close_notify (o transporte continua de quem chama) */
void tls_shutdown(tls_conn* c);
void tls_free(tls_conn* c);
const char* tls_conn_error(const tls_conn* c);
int tls_conn_cert_ok(const tls_conn* c);
const char* tls_conn_security(const tls_conn* c);
/* 0x0304 (TLS 1.3) ou 0x0303 (1.2); 0 antes do handshake */
int tls_conn_version(const tls_conn* c);
/* certificado do servidor (DER da folha) ou NULL */
const unsigned char* tls_peer_cert(const tls_conn* c, int* len);

/* Lojas de raizes confiaveis */
x509_store* x509_store_new(void);
/* 0 = aceita; -1 = certificado ilegivel ou algoritmo nao suportado */
int x509_store_add(x509_store* s, const unsigned char* der, int len);
int x509_store_count(const x509_store* s);
void x509_store_free(x509_store* s);
/* as raizes embutidas (roots.c); NULL se compilado com TLS_NO_BUILTIN_ROOTS */
const x509_store* x509_default_roots(void);

/* Gerador para chaves: RDSEED/RDRAND (builds com gcc) + k_random, por HKDF */
void tls_random(void* out, int n);

#endif
