#ifndef WINFROMRUST_CRYPTO_H
#define WINFROMRUST_CRYPTO_H

#include <stdint.h>

/* SHA-256 */
typedef struct {
	uint32_t h[8];
	uint64_t len;
	uint8_t buf[64];
	uint32_t buflen;
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const uint8_t *data, uint32_t len);
void sha256_final(sha256_ctx *ctx, uint8_t out[32]);
void sha256_oneshot(const uint8_t *data, uint32_t len, uint8_t out[32]);

/* SHA-512 / SHA-384 */
typedef struct {
	uint64_t h[8];
	uint64_t len;
	uint8_t buf[128];
	uint32_t buflen;
} sha512_ctx;

void sha512_init(sha512_ctx *ctx);
void sha384_init(sha512_ctx *ctx);
void sha512_update(sha512_ctx *ctx, const uint8_t *data, uint32_t len);
void sha512_final(sha512_ctx *ctx, uint8_t out[64]);
void sha384_oneshot(const uint8_t *data, uint32_t len, uint8_t out[48]);
void sha512_oneshot(const uint8_t *data, uint32_t len, uint8_t out[64]);

/* HMAC-SHA256 */
typedef struct {
	sha256_ctx inner;
	sha256_ctx outer;
} hmac256_ctx;

void hmac256_init(hmac256_ctx *ctx, const uint8_t *key, uint32_t key_len);
void hmac256_update(hmac256_ctx *ctx, const uint8_t *data, uint32_t len);
void hmac256_final(hmac256_ctx *ctx, uint8_t out[32]);

/* TLS 1.2 PRF with SHA-256: PRF(secret, label, seed) */
void tls_prf_sha256(const uint8_t *secret, uint32_t secret_len,
		    const char *label, const uint8_t *seed, uint32_t seed_len,
		    uint8_t *out, uint32_t out_len);

/* AES-128 (encrypt only - GCM uses encrypt for both directions) */
typedef struct {
	uint8_t rk[176];	/* 11 round keys */
} aes128_ctx;

void aes128_key_expand(aes128_ctx *ctx, const uint8_t key[16]);
void aes128_encrypt_block(const aes128_ctx *ctx, const uint8_t in[16],
			  uint8_t out[16]);

/* AES-128-GCM: nonce is 12 bytes; encrypt appends a 16-byte tag. */
void aes128_gcm_encrypt(const uint8_t key[16], const uint8_t nonce[12],
			const uint8_t *aad, uint32_t aad_len,
			const uint8_t *plain, uint32_t len,
			uint8_t *out_cipher, uint8_t tag[16]);
/* Returns 0 on tag success, -1 on authentication failure. */
int aes128_gcm_decrypt(const uint8_t key[16], const uint8_t nonce[12],
		       const uint8_t *aad, uint32_t aad_len,
		       const uint8_t *cipher, uint32_t len,
		       uint8_t *out_plain, const uint8_t tag[16]);

#endif
