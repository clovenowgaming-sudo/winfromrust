/* WinFromRust OS - unsigned big-integer arithmetic (see bigint.h).
 * Multiplication is schoolbook into a 2x limb product, reduction is
 * bitwise long division. Sizes are tracked by significant limbs so
 * 256/384-bit operands stay fast; 4096-bit RSA still works. */
#include <kernel.h>
#include <bigint.h>

static void big_trim(Big *a)
{
	while (a->len > 0 && a->w[a->len - 1] == 0)
		a->len--;
}

void big_zero(Big *a)
{
	memset(a, 0, sizeof(*a));
}

int big_is_zero(const Big *a)
{
	return a->len == 0;
}

void big_from_be(Big *out, const uint8_t *bytes, uint32_t len)
{
	uint32_t i;
	big_zero(out);
	for (i = 0; i < len; i++) {
		uint32_t from_end = len - 1 - i;
		uint32_t limb = from_end >> 2;
		uint32_t shift = (from_end & 3) << 3;
		if (limb >= BIG_MAX_LIMBS)
			break;
		out->w[limb] |= (uint32_t)bytes[i] << shift;
	}
	out->len = (len + 3) >> 2;
	if (out->len > BIG_MAX_LIMBS)
		out->len = BIG_MAX_LIMBS;
	big_trim(out);
}

void big_to_be(const Big *a, uint8_t *out, uint32_t size)
{
	uint32_t i;
	for (i = 0; i < size; i++) {
		uint32_t from_end = size - 1 - i;
		uint32_t limb = from_end >> 2;
		uint32_t shift = (from_end & 3) << 3;
		if (limb < a->len)
			out[i] = (uint8_t)(a->w[limb] >> shift);
		else
			out[i] = 0;
	}
}

int big_cmp(const Big *a, const Big *b)
{
	uint32_t i;
	if (a->len != b->len)
		return a->len > b->len ? 1 : -1;
	for (i = a->len; i > 0; i--) {
		if (a->w[i - 1] != b->w[i - 1])
			return a->w[i - 1] > b->w[i - 1] ? 1 : -1;
	}
	return 0;
}

/* raw array helpers over little-endian limbs with explicit lengths */
static int raw_cmp(const uint32_t *a, uint32_t alen,
		   const uint32_t *b, uint32_t blen)
{
	while (alen > 1 && a[alen - 1] == 0)
		alen--;
	while (blen > 1 && b[blen - 1] == 0)
		blen--;
	if (alen != blen)
		return alen > blen ? 1 : -1;
	while (alen > 0) {
		alen--;
		if (a[alen] != b[alen])
			return a[alen] > b[alen] ? 1 : -1;
	}
	return 0;
}

/* a -= b over alen limbs, assuming a >= b. */
static void raw_sub(uint32_t *a, uint32_t alen, const uint32_t *b,
		    uint32_t blen)
{
	uint32_t borrow = 0;
	uint32_t i;
	for (i = 0; i < alen; i++) {
		uint32_t bi = i < blen ? b[i] : 0;
		uint32_t res = a[i] - bi - borrow;
		borrow = ((uint64_t)a[i] < (uint64_t)bi + borrow) ? 1 : 0;
		a[i] = res;
	}
}

#define RAW_SUB(a, alen, b, blen) raw_sub(a, alen, b, blen)

void big_reduce_limbs(const uint32_t *limbs, uint32_t nlimbs, const Big *mod,
		      Big *out)
{
	uint32_t rem[BIG_MAX_LIMBS + 1];
	uint32_t rlen = 1;
	uint32_t top_bit;
	uint32_t i;
	int bit;

	memset(rem, 0, sizeof(rem));
	if (mod->len == 0) {
		big_zero(out);
		return;
	}
	/* highest set bit index */
	top_bit = 0;
	for (i = nlimbs; i > 0; i--) {
		if (limbs[i - 1] != 0) {
			uint32_t v = limbs[i - 1];
			int b = 31;
			top_bit = (i - 1) * 32;
			while (b > 0 && !(v & (1u << b)))
				b--;
			top_bit += (uint32_t)b;
			break;
		}
	}
	for (bit = (int)top_bit; bit >= 0; bit--) {
		uint32_t carry = 0;
		uint32_t limb_bit =
			((limbs[bit >> 5] >> (bit & 31)) & 1u);
		/* rem = rem * 2 + limb_bit */
		for (i = 0; i < rlen; i++) {
			uint32_t new_carry = rem[i] >> 31;
			rem[i] = (rem[i] << 1) | carry;
			carry = new_carry;
		}
		if (carry) {
			rem[rlen] = carry;
			rlen++;
		}
		rem[0] |= limb_bit;
		while (rlen > 1 && rem[rlen - 1] == 0)
			rlen--;
		if (raw_cmp(rem, rlen, mod->w, mod->len) >= 0) {
			RAW_SUB(rem, rlen, mod->w, mod->len);
			while (rlen > 1 && rem[rlen - 1] == 0)
				rlen--;
		}
	}
	big_zero(out);
	memcpy(out->w, rem, rlen * sizeof(uint32_t));
	out->len = rlen;
	big_trim(out);
}

void big_reduce_be(const uint8_t *bytes, uint32_t len, const Big *mod,
		   Big *out)
{
	Big rem;
	int bit;
	uint32_t total_bits = len * 8;
	big_zero(&rem);
	for (bit = 0; bit < (int)total_bits; bit++) {
		/* process MSB first: byte index from the front */
		uint32_t byte_idx = (uint32_t)bit >> 3;
		uint32_t bit_in_byte = 7 - ((uint32_t)bit & 7);
		uint32_t b = (bytes[byte_idx] >> bit_in_byte) & 1u;
		/* rem = rem*2 + b, then reduce once */
		uint32_t carry = b;
		uint32_t i;
		/* shift rem left by 1 with carry-in = b in lowest bit */
		uint32_t new_carry;
		if (rem.len == 0) {
			rem.len = 1;
			rem.w[0] = 0;
		}
		new_carry = 0;
		for (i = 0; i < rem.len; i++) {
			uint32_t nc = rem.w[i] >> 31;
			rem.w[i] = (rem.w[i] << 1) | new_carry;
			new_carry = nc;
		}
		(void)carry;
		if (new_carry && rem.len < BIG_MAX_LIMBS) {
			rem.w[rem.len] = new_carry;
			rem.len++;
		}
		rem.w[0] |= b;
		big_trim(&rem);
		if (big_cmp(&rem, mod) >= 0) {
			/* rem -= mod (one subtraction suffices: rem < 2*mod) */
			uint32_t borrow = 0;
			uint32_t j;
			for (j = 0; j < rem.len; j++) {
				uint32_t bi = j < mod->len ? mod->w[j] : 0;
				uint32_t res = rem.w[j] - bi - borrow;
				borrow = ((uint64_t)rem.w[j] <
					  (uint64_t)bi + borrow) ? 1 : 0;
				rem.w[j] = res;
			}
			big_trim(&rem);
		}
	}
	*out = rem;
}

void big_mod_add(const Big *a, const Big *b, const Big *mod, Big *out)
{
	uint32_t tmp[BIG_MAX_LIMBS + 1];
	uint32_t n = a->len > b->len ? a->len : b->len;
	uint32_t i;
	uint64_t carry = 0;
	Big sum;
	memset(tmp, 0, sizeof(tmp));
	for (i = 0; i < n; i++) {
		uint64_t cur = carry;
		if (i < a->len)
			cur += a->w[i];
		if (i < b->len)
			cur += b->w[i];
		tmp[i] = (uint32_t)cur;
		carry = cur >> 32;
	}
	tmp[n] = (uint32_t)carry;
	big_reduce_limbs(tmp, n + 1, mod, &sum);
	*out = sum;
}

void big_mod_sub(const Big *a, const Big *b, const Big *mod, Big *out)
{
	uint32_t tmp[BIG_MAX_LIMBS + 1];
	uint32_t i;
	uint32_t borrow = 0;
	Big diff;
	if (big_cmp(a, b) >= 0) {
		memset(tmp, 0, sizeof(tmp));
		for (i = 0; i < a->len; i++) {
			uint32_t bi = i < b->len ? b->w[i] : 0;
			uint32_t res = a->w[i] - bi - borrow;
			borrow = ((uint64_t)a->w[i] <
				  (uint64_t)bi + borrow) ? 1 : 0;
			tmp[i] = res;
		}
		big_reduce_limbs(tmp, a->len, mod, &diff);
	} else {
		/* diff = a + mod - b */
		uint64_t carry = 0;
		uint32_t n = mod->len > a->len ? mod->len : a->len;
		memset(tmp, 0, sizeof(tmp));
		for (i = 0; i < n; i++) {
			uint64_t cur = carry;
			if (i < a->len)
				cur += a->w[i];
			if (i < mod->len)
				cur += mod->w[i];
			tmp[i] = (uint32_t)cur;
			carry = cur >> 32;
		}
		tmp[n] = (uint32_t)carry;
		for (i = 0; i < n + 1; i++) {
			uint32_t bi = i < b->len ? b->w[i] : 0;
			uint32_t orig = tmp[i];
			uint32_t res = tmp[i] - bi - borrow;
			borrow = ((uint64_t)orig < (uint64_t)bi + borrow) ? 1 : 0;
			tmp[i] = res;
		}
		big_reduce_limbs(tmp, n + 1, mod, &diff);
	}
	*out = diff;
}

void big_mod_mul(const Big *a, const Big *b, const Big *mod, Big *out)
{
	uint32_t prod[BIG_MAX_LIMBS * 2];
	uint32_t i, j;
	memset(prod, 0, sizeof(prod));
	for (i = 0; i < a->len; i++) {
		uint64_t carry = 0;
		for (j = 0; j < b->len; j++) {
			uint64_t cur = (uint64_t)a->w[i] * b->w[j] +
				       prod[i + j] + carry;
			prod[i + j] = (uint32_t)cur;
			carry = cur >> 32;
		}
		if (carry)
			prod[i + b->len] = (uint32_t)carry;
	}
	big_reduce_limbs(prod, a->len + b->len, mod, out);
}

void big_mod_mul_small(const Big *a, uint32_t m, const Big *mod, Big *out)
{
	uint32_t prod[BIG_MAX_LIMBS + 1];
	uint32_t i;
	uint64_t carry = 0;
	memset(prod, 0, sizeof(prod));
	for (i = 0; i < a->len; i++) {
		uint64_t cur = (uint64_t)a->w[i] * m + carry;
		prod[i] = (uint32_t)cur;
		carry = cur >> 32;
	}
	prod[a->len] = (uint32_t)carry;
	big_reduce_limbs(prod, a->len + 1, mod, out);
}

void big_modexp_small(const Big *base, uint32_t e, const Big *mod, Big *out)
{
	Big result;
	Big b;
	int bit;
	big_zero(&result);
	result.len = 1;
	result.w[0] = 1;
	big_reduce_limbs(base->w, base->len, mod, &b);
	if (big_cmp(&result, mod) >= 0)
		big_reduce_limbs(result.w, result.len, mod, &result);
	for (bit = 30; bit >= 0; bit--) {
		Big tmp;
		big_mod_mul(&result, &result, mod, &tmp);
		result = tmp;
		if ((e >> bit) & 1u) {
			big_mod_mul(&result, &b, mod, &tmp);
			result = tmp;
		}
	}
	*out = result;
}

void big_modexp_be(const uint8_t *base, uint32_t base_len,
		   const uint8_t *exp, uint32_t exp_len,
		   const uint8_t *mod, uint32_t mod_len,
		   uint8_t *out, uint32_t out_size)
{
	Big mod_big;
	Big base_big;
	Big result;
	Big tmp;
	uint32_t total_bits = exp_len * 8;
	uint32_t bit;

	big_from_be(&mod_big, mod, mod_len);
	big_reduce_be(base, base_len, &mod_big, &base_big);
	big_zero(&result);
	result.len = 1;
	result.w[0] = 1;
	if (big_cmp(&result, &mod_big) >= 0)
		big_reduce_limbs(result.w, result.len, &mod_big, &result);
	for (bit = 0; bit < total_bits; bit++) {
		uint32_t byte_idx = bit >> 3;
		uint32_t bit_in_byte = 7 - (bit & 7);
		uint32_t ebit = (exp[byte_idx] >> bit_in_byte) & 1u;
		big_mod_mul(&result, &result, &mod_big, &tmp);
		result = tmp;
		if (ebit) {
			big_mod_mul(&result, &base_big, &mod_big, &tmp);
			result = tmp;
		}
	}
	big_to_be(&result, out, out_size);
}

void big_sub_small(Big *a, uint32_t v)
{
	uint32_t i = 0;
	uint32_t borrow = v;
	while (borrow && i < a->len) {
		uint32_t res = a->w[i] - borrow;
		borrow = (res > a->w[i]) ? 1 : 0;
		a->w[i] = res;
		i++;
	}
	big_trim(a);
}
