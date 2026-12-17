/* WinFromRust OS - SHA-256 / SHA-512 / SHA-384 (FIPS 180-4).
 * Constants live in kernel/sha_consts.h (generated exactly). */
#include <kernel.h>
#include <crypto.h>
#include "sha_consts.h"

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static void put32be(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)((v >> 16) & 0xFF);
	p[2] = (uint8_t)((v >> 8) & 0xFF);
	p[3] = (uint8_t)v;
}

static void put64be(uint8_t *p, uint64_t v)
{
	/* Byte-reverse via memory (host is little-endian x86): avoids
	 * variable 64-bit shifts, which need libgcc helpers on i686. */
	uint8_t tmp[8];
	int i;
	memcpy(tmp, &v, 8);
	for (i = 0; i < 8; i++)
		p[i] = tmp[7 - i];
}

static uint32_t get32be(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
		((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t get64be(const uint8_t *p)
{
	uint64_t v = 0;
	int i;
	for (i = 0; i < 8; i++)
		v = (v << 8) | p[i];
	return v;
}

/* ---------------- SHA-256 ---------------- */

static void sha256_compress(sha256_ctx *ctx, const uint8_t *block)
{
	uint32_t w[64];
	uint32_t a, b, c, d, e, f, g, h;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = get32be(block + i * 4);
	for (i = 16; i < 64; i++) {
		uint32_t s0 = ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^
			      (w[i - 15] >> 3);
		uint32_t s1 = ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^
			      (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = ctx->h[0]; b = ctx->h[1]; c = ctx->h[2]; d = ctx->h[3];
	e = ctx->h[4]; f = ctx->h[5]; g = ctx->h[6]; h = ctx->h[7];
	for (i = 0; i < 64; i++) {
		uint32_t s1 = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25);
		uint32_t ch = (e & f) ^ (~e & g);
		uint32_t t1 = h + s1 + ch + SHA256_K[i] + w[i];
		uint32_t s0 = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = s0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
	ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

void sha256_init(sha256_ctx *ctx)
{
	int i;
	for (i = 0; i < 8; i++)
		ctx->h[i] = SHA256_H0[i];
	ctx->len = 0;
	ctx->buflen = 0;
}

void sha256_update(sha256_ctx *ctx, const uint8_t *data, uint32_t len)
{
	ctx->len += len;
	while (len > 0) {
		uint32_t take = 64 - ctx->buflen;
		if (take > len)
			take = len;
		memcpy(ctx->buf + ctx->buflen, data, take);
		ctx->buflen += take;
		data += take;
		len -= take;
		if (ctx->buflen == 64) {
			sha256_compress(ctx, ctx->buf);
			ctx->buflen = 0;
		}
	}
}

void sha256_final(sha256_ctx *ctx, uint8_t out[32])
{
	uint64_t bitlen = ctx->len << 3;
	uint8_t pad = 0x80;
	uint8_t zero = 0;
	int i;

	sha256_update(ctx, &pad, 1);
	/* update() changed ctx->len; recompute padding from buflen */
	while (ctx->buflen != 56)
		sha256_update(ctx, &zero, 1);
	{
		uint8_t lenbuf[8];
		put64be(lenbuf, bitlen);
		sha256_update(ctx, lenbuf, 8);
	}
	for (i = 0; i < 8; i++)
		put32be(out + i * 4, ctx->h[i]);
}

void sha256_oneshot(const uint8_t *data, uint32_t len, uint8_t out[32])
{
	sha256_ctx ctx;
	sha256_init(&ctx);
	sha256_update(&ctx, data, len);
	sha256_final(&ctx, out);
}

/* ---------------- SHA-512 / SHA-384 ---------------- */

static void sha512_compress(sha512_ctx *ctx, const uint8_t *block)
{
	uint64_t w[80];
	uint64_t a, b, c, d, e, f, g, h;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = get64be(block + i * 8);
	for (i = 16; i < 80; i++) {
		uint64_t s0 = ROR64(w[i - 15], 1) ^ ROR64(w[i - 15], 8) ^
			      (w[i - 15] >> 7);
		uint64_t s1 = ROR64(w[i - 2], 19) ^ ROR64(w[i - 2], 61) ^
			      (w[i - 2] >> 6);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = ctx->h[0]; b = ctx->h[1]; c = ctx->h[2]; d = ctx->h[3];
	e = ctx->h[4]; f = ctx->h[5]; g = ctx->h[6]; h = ctx->h[7];
	for (i = 0; i < 80; i++) {
		uint64_t s1 = ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41);
		uint64_t ch = (e & f) ^ (~e & g);
		uint64_t t1 = h + s1 + ch + SHA512_K[i] + w[i];
		uint64_t s0 = ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39);
		uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
		uint64_t t2 = s0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
	ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

void sha512_init(sha512_ctx *ctx)
{
	int i;
	for (i = 0; i < 8; i++)
		ctx->h[i] = SHA512_H0[i];
	ctx->len = 0;
	ctx->buflen = 0;
}

void sha384_init(sha512_ctx *ctx)
{
	int i;
	for (i = 0; i < 8; i++)
		ctx->h[i] = SHA384_H0[i];
	ctx->len = 0;
	ctx->buflen = 0;
}

void sha512_update(sha512_ctx *ctx, const uint8_t *data, uint32_t len)
{
	ctx->len += len;
	while (len > 0) {
		uint32_t take = 128 - ctx->buflen;
		if (take > len)
			take = len;
		memcpy(ctx->buf + ctx->buflen, data, take);
		ctx->buflen += take;
		data += take;
		len -= take;
		if (ctx->buflen == 128) {
			sha512_compress(ctx, ctx->buf);
			ctx->buflen = 0;
		}
	}
}

void sha512_final(sha512_ctx *ctx, uint8_t out[64])
{
	uint64_t bitlen_lo = ctx->len << 3;
	uint8_t pad = 0x80;
	uint8_t zero = 0;
	uint8_t lenbuf[16];
	int i;

	memset(lenbuf, 0, 8);		/* high 64 bits of bit length */
	put64be(lenbuf + 8, bitlen_lo);
	sha512_update(ctx, &pad, 1);
	while (ctx->buflen != 112)
		sha512_update(ctx, &zero, 1);
	sha512_update(ctx, lenbuf, 16);
	for (i = 0; i < 8; i++)
		put64be(out + i * 8, ctx->h[i]);
}

void sha512_oneshot(const uint8_t *data, uint32_t len, uint8_t out[64])
{
	sha512_ctx ctx;
	sha512_init(&ctx);
	sha512_update(&ctx, data, len);
	sha512_final(&ctx, out);
}

void sha384_oneshot(const uint8_t *data, uint32_t len, uint8_t out[48])
{
	sha512_ctx ctx;
	uint8_t full[64];
	sha384_init(&ctx);
	sha512_update(&ctx, data, len);
	sha512_final(&ctx, full);
	memcpy(out, full, 48);
}

/* ---------------- HMAC-SHA256 + TLS PRF ---------------- */

void hmac256_init(hmac256_ctx *ctx, const uint8_t *key, uint32_t key_len)
{
	uint8_t k[64];
	uint8_t pad[64];
	uint32_t i;

	memset(k, 0, sizeof(k));
	if (key_len > 64) {
		sha256_oneshot(key, key_len, k);
	} else {
		memcpy(k, key, key_len);
	}
	for (i = 0; i < 64; i++)
		pad[i] = (uint8_t)(k[i] ^ 0x36);
	sha256_init(&ctx->inner);
	sha256_update(&ctx->inner, pad, 64);
	for (i = 0; i < 64; i++)
		pad[i] = (uint8_t)(k[i] ^ 0x5C);
	sha256_init(&ctx->outer);
	sha256_update(&ctx->outer, pad, 64);
}

void hmac256_update(hmac256_ctx *ctx, const uint8_t *data, uint32_t len)
{
	sha256_update(&ctx->inner, data, len);
}

void hmac256_final(hmac256_ctx *ctx, uint8_t out[32])
{
	uint8_t inner_digest[32];
	sha256_final(&ctx->inner, inner_digest);
	sha256_update(&ctx->outer, inner_digest, 32);
	sha256_final(&ctx->outer, out);
}

void tls_prf_sha256(const uint8_t *secret, uint32_t secret_len,
		    const char *label, const uint8_t *seed, uint32_t seed_len,
		    uint8_t *out, uint32_t out_len)
{
	uint8_t a[32];
	uint8_t block[32];
	uint32_t label_len = 0;
	uint32_t done = 0;
	hmac256_ctx hc;

	while (label[label_len])
		label_len++;

	/* A(1) = HMAC(secret, label || seed) */
	hmac256_init(&hc, secret, secret_len);
	hmac256_update(&hc, (const uint8_t *)label, label_len);
	hmac256_update(&hc, seed, seed_len);
	hmac256_final(&hc, a);

	while (done < out_len) {
		uint32_t take = out_len - done;
		if (take > 32)
			take = 32;
		hmac256_init(&hc, secret, secret_len);
		hmac256_update(&hc, a, 32);
		hmac256_update(&hc, (const uint8_t *)label, label_len);
		hmac256_update(&hc, seed, seed_len);
		hmac256_final(&hc, block);
		memcpy(out + done, block, take);
		done += take;
		if (done < out_len) {
			hmac256_init(&hc, secret, secret_len);
			hmac256_update(&hc, a, 32);
			hmac256_final(&hc, a);
		}
	}
}
