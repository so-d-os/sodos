/* tlsport.h - o que muda entre a TLS.DLL (cc + libc do SODOS) e o WINE.DLL
 * (gcc, sem a libc: o malloc dela guarda estado num static, e o static do
 * WINE.DLL e o mesmo para todos os processos).
 *
 * Com -DTLS_PORT_EXTERN quem compila da as tres funcoes abaixo (no WINE, o
 * heap do processo). */
#ifndef TLSPORT_H
#define TLSPORT_H

#ifdef TLS_PORT_EXTERN
#include <stddef.h>
void* tls_port_malloc(size_t n);
void* tls_port_realloc(void* p, size_t n);
void tls_port_free(void* p);
#define TLS_MALLOC(n) tls_port_malloc(n)
#define TLS_REALLOC(p, n) tls_port_realloc(p, n)
#define TLS_FREE(p) tls_port_free(p)
#else
#include <stdlib.h>
#define TLS_MALLOC(n) malloc(n)
#define TLS_REALLOC(p, n) realloc(p, n)
#define TLS_FREE(p) free(p)
#endif

#endif
