/* WinFromRust OS - AES-128 block encryption + AES-GCM (SP 800-38D).
 * The S-box is generated at first use from GF(2^8) inverses plus the
 * affine transform, so no 256-byte table has to be transcribed. */
#include <kernel.h>
#include <crypto.h>

static uint8_t aes_sbox[256];
static int aes_sbox_ready = 0;

static uint8_t gf_xtime(uint8_t x)
{
	return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0x00));
}

static uint8_t gf_mul(uint8_t a, uint8_t b)
{
	uint8_t r = 0;
	while (b) {
		if (b & 1)
			r ^= a;
		a = gf_xtime(a);
		b = (uint8_t)(b >> 1);
	}
	return r;
}

static uint8_t rotl8(uint8_t x, int n)
{
	return (uint8_t)((x << n) | (x >> (8 - n)));
}

static void aes_init_sbox(void)
{
	uint32_t i, j;
	if (aes_sbox_ready)
		return;
	aes_sbox_ready = 1;
	for (i = 0; i < 256; i++) {
		uint8_t inv = 0;
		if (i != 0) {
			for (j = 1; j < 256; j++) {
				if (gf_mul((uint8_t)i, (uint8_t)j) == 1) {
					inv = (uint8_t)j;
					break;
				}
			}
		}
		aes_sbox[i] = (uint8_t)(inv ^ rotl8(inv, 1) ^ rotl8(inv, 2) ^
				       rotl8(inv, 3) ^ rotl8(inv, 4) ^ 0x63);
	}
}

void aes128_key_expand(aes128_ctx *ctx, const uint8_t key[16])
{
	static const uint8_t rcon[10] = {
		0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36
	};
	uint32_t i;
	int j;

	aes_init_sbox();
	memcpy(ctx->rk, key, 16);
	for (i = 4; i < 44; i++) {
		uint8_t t[4];
		memcpy(t, ctx->rk + (i - 1) * 4, 4);
		if (i % 4 == 0) {
			uint8_t first = t[0];
			t[0] = (uint8_t)(aes_sbox[t[1]] ^ rcon[i / 4 - 1]);
			t[1] = aes_sbox[t[2]];
			t[2] = aes_sbox[t[3]];
			t[3] = aes_sbox[first];
		}
		for (j = 0; j < 4; j++)
			ctx->rk[i * 4 + j] =
				(uint8_t)(ctx->rk[(i - 4) * 4 + j] ^ t[j]);
	}
}

static void add_round_key(uint8_t s[16], const uint8_t *rk)
{
	int i;
	for (i = 0; i < 16; i++)
		s[i] = (uint8_t)(s[i] ^ rk[i]);
}

static void sub_bytes(uint8_t s[16])
{
	int i;
	for (i = 0; i < 16; i++)
		s[i] = aes_sbox[s[i]];
}

static void shift_rows(uint8_t s[16])
{
	uint8_t t[16];
	int r, c;
	memcpy(t, s, 16);
	for (r = 1; r < 4; r++) {
		for (c = 0; c < 4; c++)
			s[r + 4 * c] = t[r + 4 * ((c + r) & 3)];
	}
}

static void mix_columns(uint8_t s[16])
{
	int c;
	for (c = 0; c < 4; c++) {
		uint8_t *a = s + 4 * c;
		uint8_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
		a[0] = (uint8_t)(gf_mul(a0, 2) ^ gf_mul(a1, 3) ^ a2 ^ a3);
		a[1] = (uint8_t)(a0 ^ gf_mul(a1, 2) ^ gf_mul(a2, 3) ^ a3);
		a[2] = (uint8_t)(a0 ^ a1 ^ gf_mul(a2, 2) ^ gf_mul(a3, 3));
		a[3] = (uint8_t)(gf_mul(a0, 3) ^ a1 ^ a2 ^ gf_mul(a3, 2));
	}
}

void aes128_encrypt_block(const aes128_ctx *ctx, const uint8_t in[16],
			  uint8_t out[16])
{
	uint8_t s[16];
	int round;

	aes_init_sbox();
	memcpy(s, in, 16);
	add_round_key(s, ctx->rk);
	for (round = 1; round < 10; round++) {
		sub_bytes(s);
		shift_rows(s);
		mix_columns(s);
		add_round_key(s, ctx->rk + round * 16);
	}
	sub_bytes(s);
	shift_rows(s);
	add_round_key(s, ctx->rk + 160);
	memcpy(out, s, 16);
}

/* ---------------- GCM ---------------- */

static void gf128_mul(const uint8_t x[16], const uint8_t y[16],
		      uint8_t out[16])
{
	uint8_t z[16];
	uint8_t v[16];
	int i, j;

	memset(z, 0, 16);
	memcpy(v, y, 16);
	for (i = 0; i < 128; i++) {
		int bit = (x[i >> 3] >> (7 - (i & 7))) & 1;
		uint8_t lsb;
		if (bit) {
			for (j = 0; j < 16; j++)
				z[j] = (uint8_t)(z[j] ^ v[j]);
		}
		lsb = (uint8_t)(v[15] & 1);
		for (j = 15; j > 0; j--)
			v[j] = (uint8_t)((v[j] >> 1) | ((v[j - 1] & 1) << 7));
		v[0] = (uint8_t)(v[0] >> 1);
		if (lsb)
			v[0] ^= 0xE1;
	}
	memcpy(out, z, 16);
}

static void ghash_update(const uint8_t h[16], const uint8_t *data,
			 uint32_t len, uint8_t state[16])
{
	uint32_t off = 0;
	while (off < len) {
		uint8_t block[16];
		uint32_t take = len - off;
		uint32_t i;
		if (take > 16)
			take = 16;
		memset(block, 0, 16);
		memcpy(block, data + off, take);
		for (i = 0; i < 16; i++)
			state[i] = (uint8_t)(state[i] ^ block[i]);
		gf128_mul(state, h, block);
		memcpy(state, block, 16);
		off += take;
	}
}

static void inc32_counter(uint8_t counter[16])
{
	uint32_t v = ((uint32_t)counter[12] << 24) |
		((uint32_t)counter[13] << 16) |
		((uint32_t)counter[14] << 8) | counter[15];
	v++;
	counter[12] = (uint8_t)(v >> 24);
	counter[13] = (uint8_t)((v >> 16) & 0xFF);
	counter[14] = (uint8_t)((v >> 8) & 0xFF);
	counter[15] = (uint8_t)v;
}

static void gcm_crypt(const aes128_ctx *ctx, const uint8_t j0[16],
		      const uint8_t *in, uint32_t len, uint8_t *out)
{
	uint8_t counter[16];
	uint8_t stream[16];
	uint32_t off = 0;

	memcpy(counter, j0, 16);
	while (off < len) {
		uint32_t take = len - off;
		uint32_t i;
		if (take > 16)
			take = 16;
		inc32_counter(counter);
		aes128_encrypt_block(ctx, counter, stream);
		for (i = 0; i < take; i++)
			out[off + i] = (uint8_t)(in[off + i] ^ stream[i]);
		off += take;
	}
}

static void gcm_compute_tag(const aes128_ctx *ctx, const uint8_t j0[16],
			    const uint8_t *aad, uint32_t aad_len,
			    const uint8_t *cipher, uint32_t cipher_len,
			    uint8_t tag[16])
{
	uint8_t h[16];
	uint8_t zero_block[16];
	uint8_t state[16];
	uint8_t len_block[16];
	uint8_t ek_j0[16];
	uint64_t aad_bits = (uint64_t)aad_len << 3;
	uint64_t cipher_bits = (uint64_t)cipher_len << 3;
	int i;

	memset(zero_block, 0, 16);
	aes128_encrypt_block(ctx, zero_block, h);
	memset(state, 0, 16);
	if (aad_len > 0)
		ghash_update(h, aad, aad_len, state);
	if (cipher_len > 0)
		ghash_update(h, cipher, cipher_len, state);
	memset(len_block, 0, 16);
	{
		/* little-endian host: reverse bytes of each u64 */
		uint8_t tmp[8];
		memcpy(tmp, &aad_bits, 8);
		for (i = 0; i < 8; i++)
			len_block[i] = tmp[7 - i];
		memcpy(tmp, &cipher_bits, 8);
		for (i = 0; i < 8; i++)
			len_block[8 + i] = tmp[7 - i];
	}
	for (i = 0; i < 16; i++)
		state[i] = (uint8_t)(state[i] ^ len_block[i]);
	gf128_mul(state, h, len_block);
	memcpy(state, len_block, 16);
	aes128_encrypt_block(ctx, j0, ek_j0);
	for (i = 0; i < 16; i++)
		tag[i] = (uint8_t)(state[i] ^ ek_j0[i]);
}

void aes128_gcm_encrypt(const uint8_t key[16], const uint8_t nonce[12],
			const uint8_t *aad, uint32_t aad_len,
			const uint8_t *plain, uint32_t len,
			uint8_t *out_cipher, uint8_t tag[16])
{
	aes128_ctx ctx;
	uint8_t j0[16];

	aes128_key_expand(&ctx, key);
	memcpy(j0, nonce, 12);
	j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
	if (len > 0)
		gcm_crypt(&ctx, j0, plain, len, out_cipher);
	gcm_compute_tag(&ctx, j0, aad, aad_len, out_cipher, len, tag);
}

int aes128_gcm_decrypt(const uint8_t key[16], const uint8_t nonce[12],
		       const uint8_t *aad, uint32_t aad_len,
		       const uint8_t *cipher, uint32_t len,
		       uint8_t *out_plain, const uint8_t tag[16])
{
	aes128_ctx ctx;
	uint8_t j0[16];
	uint8_t expected[16];
	uint8_t diff = 0;
	uint32_t i;

	aes128_key_expand(&ctx, key);
	memcpy(j0, nonce, 12);
	j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
	gcm_compute_tag(&ctx, j0, aad, aad_len, cipher, len, expected);
	for (i = 0; i < 16; i++)
		diff = (uint8_t)(diff | (expected[i] ^ tag[i]));
	if (diff != 0)
		return -1;
	if (len > 0)
		gcm_crypt(&ctx, j0, cipher, len, out_plain);
	return 0;
}
