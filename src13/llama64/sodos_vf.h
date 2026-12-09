// sodos_vf.h - arquivos do modelo, memoria alta e linhas lidas sob demanda (SODOS).
#pragma once
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#else
#include <stdbool.h>
#endif
// Arquivo comum do SODOS (< 2 GB) ou um mapa "SODOSMAP1" (mapa.py): a lista dos
// setores de um arquivo do ext4 noutro SSD, lidos com k_nvme_disk_read.
typedef struct sodos_vf sodos_vf;
sodos_vf* sodos_vf_open(const char* path);        // NULL = erro (motivo em sodos_vf_error)
void      sodos_vf_close(sodos_vf* f);
uint64_t  sodos_vf_size(const sodos_vf* f);
// Le n bytes exatos a partir de off; 0 = ok. Pode ser chamada de varias threads.
int       sodos_vf_read(sodos_vf* f, void* dst, size_t n, uint64_t off);
// Como a anterior, com um cache de 1 MB (para o cabecalho GGUF, lido aos pedacos).
int       sodos_vf_read_cached(sodos_vf* f, void* dst, size_t n, uint64_t off);
const char* sodos_vf_error(void);

// "Mapa" de um arquivo inteiro em enderecos que nao existem (0x6000...): so o
// get_rows do ggml o usa, lendo do disco a linha pedida.
void* sodos_lazy_map(sodos_vf* f);
static inline int sodos_is_lazy(const void* p) { return ((uintptr_t)p >> 44) == 6; }
// Se p e de um mapa, le n bytes num buffer da thread e devolve o buffer.
const void* sodos_lazy_row(const void* p, size_t n);

void* sodos_aligned_malloc(size_t n, size_t align);   // blocos grandes: k_hmalloc
void  sodos_aligned_free(void* p);
void  sodos_set_affinity(const bool* mask, int n);
// pthread_create com pilha de 2 MB
int   sodos_big_thread(pthread_t* th, const void* attr, void* (*fn)(void*), void* arg);
#ifdef __cplusplus
}
#endif
