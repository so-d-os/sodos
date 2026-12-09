/* wtls.h - TLS e TCP para o WinHTTP (wtls.c). Ver docs/08-winhttp-tls.md. */
#ifndef WTLS_H
#define WTLS_H
#include <tls.h>

/* conexao TCP sobre k_sock_* com tempos do WinHTTP (0 = sem limite) */
struct wtcp {
  int k;                 /* k_sock; 0 = fechado */
  int send_ms, recv_ms;
  volatile int* cancel;  /* != 0: interrompe a espera (fechar o handle) */
  int timed_out;         /* a ultima falha foi tempo esgotado */
};

/* 0 ou o erro do WinHTTP: 12007 nome, 12029 nao conectou, 12002 tempo, 12017 cancelado */
int wtcp_connect(struct wtcp* t, const char* host, int port, int resolve_ms, int connect_ms);
/* transporte do tls_new: devolve len / >0 lidos, 0 fechou, -1 erro ou tempo, -3 cancelado */
int wtcp_send(void* t, const void* data, int len);
int wtcp_recv(void* t, void* data, int cap);
void wtcp_close(struct wtcp* t);
/* a ultima falha do wtcp_send/wtcp_recv foi tempo esgotado */
int wtcp_timed_out(const struct wtcp* t);

/* raizes do D:\SODOS\CACERT.PEM, lidas uma vez por processo */
const x509_store* wtls_roots(void);
/* SET WINE_TLS_NOVERIFY=1: aceita qualquer certificado (o WINE_NOVERIFY geral nao vale aqui) */
int wtls_noverify(void);

#endif
