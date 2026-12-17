#ifndef WINFROMRUST_BIGINT_H
#define WINFROMRUST_BIGINT_H

#include <stdint.h>

/* Fixed-capacity unsigned big integers (little-endian 32-bit limbs).
 * Sized for RSA-4096 and X25519 field arithmetic. Multiplication is
 * schoolbook; reduction is bitwise long division - simple and
 * correct, fast enough for public-key operations with small (or
 * 256-384 bit) exponents, which is all a TLS client needs. */
#define BIG_MAX_LIMBS 128
#define BIG_MAX_BYTES (BIG_MAX_LIMBS * 4)

typedef struct {
	uint32_t len;	/* significant limbs (0 = zero) */
	uint32_t w[BIG_MAX_LIMBS];
} Big;

void big_zero(Big *a);
void big_from_be(Big *out, const uint8_t *bytes, uint32_t len);
void big_to_be(const Big *a, uint8_t *out, uint32_t size);
/* Reduce a byte string modulo mod (mod given as Big). */
void big_reduce_be(const uint8_t *bytes, uint32_t len, const Big *mod,
		   Big *out);
/* Reduce a limb array (little-endian) modulo mod. */
void big_reduce_limbs(const uint32_t *limbs, uint32_t nlimbs, const Big *mod,
		      Big *out);

int big_cmp(const Big *a, const Big *b);
void big_mod_add(const Big *a, const Big *b, const Big *mod, Big *out);
void big_mod_sub(const Big *a, const Big *b, const Big *mod, Big *out);
void big_mod_mul(const Big *a, const Big *b, const Big *mod, Big *out);
void big_mod_mul_small(const Big *a, uint32_t m, const Big *mod, Big *out);

/* out = base^e mod mod, e a small 32-bit exponent (RSA public op). */
void big_modexp_small(const Big *base, uint32_t e, const Big *mod, Big *out);
/* out = base^exp mod mod with big-endian byte inputs/outputs. */
void big_modexp_be(const uint8_t *base, uint32_t base_len,
		   const uint8_t *exp, uint32_t exp_len,
		   const uint8_t *mod, uint32_t mod_len,
		   uint8_t *out, uint32_t out_size);

int big_is_zero(const Big *a);
void big_sub_small(Big *a, uint32_t v);	/* a -= v (assumes a >= v) */

#endif
