/* WinFromRust OS - X25519 per RFC 7748 (Montgomery ladder).
 * Field elements are Big integers modulo p = 2^255 - 19; the ladder
 * operations follow the RFC pseudocode directly. */
#include <kernel.h>
#include <bigint.h>
#include <x25519.h>

static Big field_p;
static int field_p_ready = 0;

static void fe_init(void)
{
	uint8_t pbytes[32];
	int i;
	if (field_p_ready)
		return;
	pbytes[0] = 0x7F;
	for (i = 1; i < 31; i++)
		pbytes[i] = 0xFF;
	pbytes[31] = 0xED;
	big_from_be(&field_p, pbytes, 32);
	field_p_ready = 1;
}

static void fe_add(const Big *a, const Big *b, Big *out)
{
	big_mod_add(a, b, &field_p, out);
}

static void fe_sub(const Big *a, const Big *b, Big *out)
{
	big_mod_sub(a, b, &field_p, out);
}

static void fe_mul(const Big *a, const Big *b, Big *out)
{
	big_mod_mul(a, b, &field_p, out);
}

static void fe_set_one(Big *a)
{
	big_zero(a);
	a->len = 1;
	a->w[0] = 1;
}

static void fe_invert(const Big *a, Big *out)
{
	Big exp_big;
	uint8_t exp_be[32];
	uint8_t base_be[32];
	uint8_t result_be[32];
	uint8_t p_be[32];

	exp_big = field_p;
	big_sub_small(&exp_big, 2);
	big_to_be(&exp_big, exp_be, 32);
	big_to_be(&field_p, p_be, 32);
	big_to_be(a, base_be, 32);
	big_modexp_be(base_be, 32, exp_be, 32, p_be, 32, result_be, 32);
	big_from_be(out, result_be, 32);
}

static void fe_swap(Big *a, Big *b, uint32_t bit)
{
	uint32_t i;
	if (!bit)
		return;
	for (i = 0; i < BIG_MAX_LIMBS; i++) {
		uint32_t t = a->w[i];
		a->w[i] = b->w[i];
		b->w[i] = t;
	}
	{
		uint32_t t = a->len;
		a->len = b->len;
		b->len = t;
	}
}

static void decode_u(const uint8_t u_in[32], Big *out)
{
	uint8_t be[32];
	int i;
	for (i = 0; i < 32; i++)
		be[i] = u_in[31 - i];
	be[0] &= 0x7F;	/* RFC 7748: mask the top bit for X25519 */
	big_reduce_be(be, 32, &field_p, out);
}

static void encode_u(const Big *a, uint8_t out[32])
{
	uint8_t be[32];
	int i;
	big_to_be(a, be, 32);
	for (i = 0; i < 32; i++)
		out[i] = be[31 - i];
}

void x25519(uint8_t out[32], const uint8_t scalar_in[32],
	    const uint8_t u_in[32])
{
	uint8_t k[32];
	Big x1, x2, z2, x3, z3;
	Big a_, aa, b_, bb, e_, c_, d_, da, cb, t1, t2;
	uint32_t swap = 0;
	int t;

	fe_init();
	memcpy(k, scalar_in, 32);
	k[0] &= 248;
	k[31] &= 127;
	k[31] |= 64;

	decode_u(u_in, &x1);
	fe_set_one(&x2);
	big_zero(&z2);
	x3 = x1;
	fe_set_one(&z3);

	for (t = 254; t >= 0; t--) {
		uint32_t kt = (k[t >> 3] >> (t & 7)) & 1u;
		swap ^= kt;
		fe_swap(&x2, &x3, swap);
		fe_swap(&z2, &z3, swap);
		swap = kt;

		fe_add(&x2, &z2, &a_);
		fe_mul(&a_, &a_, &aa);
		fe_sub(&x2, &z2, &b_);
		fe_mul(&b_, &b_, &bb);
		fe_sub(&aa, &bb, &e_);
		fe_add(&x3, &z3, &c_);
		fe_sub(&x3, &z3, &d_);
		fe_mul(&d_, &a_, &da);
		fe_mul(&c_, &b_, &cb);

		fe_add(&da, &cb, &t1);
		fe_mul(&t1, &t1, &x3);
		fe_sub(&da, &cb, &t1);
		fe_mul(&t1, &t1, &t2);
		fe_mul(&x1, &t2, &z3);

		fe_mul(&aa, &bb, &x2);
		big_mod_mul_small(&e_, 121665u, &field_p, &t1);
		fe_add(&aa, &t1, &t2);
		fe_mul(&e_, &t2, &z2);
	}
	fe_swap(&x2, &x3, swap);
	fe_swap(&z2, &z3, swap);

	{
		Big inv_z;
		Big result;
		fe_invert(&z2, &inv_z);
		fe_mul(&x2, &inv_z, &result);
		encode_u(&result, out);
	}
	memset(k, 0, sizeof(k));
}

void x25519_base(uint8_t out[32], const uint8_t scalar[32])
{
	uint8_t u[32];
	memset(u, 0, sizeof(u));
	u[0] = 9;
	x25519(out, scalar, u);
}
