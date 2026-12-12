/* sshcrypt.h - o que o SSH do git usa alem do crypto.c do TLS (SHA-256,
 * HMAC, X25519): SHA-512, Ed25519, ChaCha20, Poly1305, AES-128/256 em CTR
 * e bcrypt_pbkdf (chave do OpenSSH cifrada com senha). */
#ifndef SSHCRYPT_H
#define SSHCRYPT_H

#include "../c_compiler/tls/crypto.h"

typedef struct {
  u64 h[8];
  u64 len;
  u8 buf[128];
  int n;
} sha512_ctx;

void sha512_init(sha512_ctx* c);
void sha512_update(sha512_ctx* c, const void* data, int len);
void sha512_final(sha512_ctx* c, u8 out[64]);
void sha512(const void* data, int len, u8 out[64]);

/* Ed25519 (RFC 8032). seed = os 32 primeiros bytes da chave privada. */
void ed25519_pub(u8 pk[32], const u8 seed[32]);
void ed25519_sign(u8 sig[64], const u8* m, int n, const u8 seed[32], const u8 pk[32]);
/* 0 = assinatura valida */
int ed25519_verify(const u8 sig[64], const u8* m, int n, const u8 pk[32]);

/* ChaCha20 de nonce 8 bytes e contador 64 bits (o do chacha20-poly1305@openssh.com) */
void chacha20_xor(const u8 key[32], const u8 nonce[8], u64 counter, const u8* in, u8* out, int n);
void poly1305(u8 tag[16], const u8* m, int n, const u8 key[32]);

typedef struct {
  u8 rk[240];
  int nr;
} aes_ctx;

/* bits = 128 ou 256 */
void aes_init(aes_ctx* c, const u8* key, int bits);
void aes_block(const aes_ctx* c, const u8 in[16], u8 out[16]);
/* CTR: ctr e o contador de 128 bits (big-endian), avancado aqui.
 * n multiplo de 16. */
void aes_ctr(const aes_ctx* c, u8 ctr[16], const u8* in, u8* out, int n);

/* bcrypt_pbkdf do OpenBSD (chave privada do OpenSSH) */
void bcrypt_pbkdf(const char* pass, int plen, const u8* salt, int slen, u8* key, int klen, int rounds);

/* 0 = autotestes passaram; senao o numero do que falhou */
int sshcrypt_selftest(void);

#endif
