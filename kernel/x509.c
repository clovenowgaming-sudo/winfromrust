/* WinFromRust OS - minimal X.509 parsing + RSA chain verification.
 * See include/x509.h for scope: RSA-signed chains (SHA-256/384/512)
 * up to the embedded Mozilla root store, SAN/CN hostname matching.
 * EC-signed chains return X509_ERR_UNSUPPORTED for now. */
#include <kernel.h>
#include <crypto.h>
#include <bigint.h>
#include <roots.h>
#include <x509.h>

#ifdef X509_HOST_DEBUG
#include <stdio.h>
#define DBG(...) do { printf(__VA_ARGS__); fflush(stdout); } while (0)
#else
#define DBG(...)
#endif

#define HASH_SHA256 1
#define HASH_SHA384 2
#define HASH_SHA512 3

/* OID content bytes (value part only, without tag/length) */
static const uint8_t OID_SHA256_RSA[] =
	{0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0B};
static const uint8_t OID_SHA384_RSA[] =
	{0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0C};
static const uint8_t OID_SHA512_RSA[] =
	{0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x0D};
static const uint8_t OID_RSA_ENC[] =
	{0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x01};
static const uint8_t OID_EC_KEY[] =
	{0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01};
static const uint8_t OID_ECDSA_SHA256[] =
	{0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x02};
static const uint8_t OID_ECDSA_SHA384[] =
	{0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x03};
static const uint8_t OID_ECDSA_SHA512[] =
	{0x2A,0x86,0x48,0xCE,0x3D,0x04,0x03,0x04};
static const uint8_t OID_P256[] =
	{0x2A,0x86,0x48,0xCE,0x3D,0x03,0x01,0x07};
static const uint8_t OID_P384[] =
	{0x2B,0x81,0x04,0x00,0x22};
static const uint8_t OID_SAN[] = {0x55,0x1D,0x11};
static const uint8_t OID_CN[] = {0x55,0x04,0x03};

static const uint8_t DI_SHA256[] = {
	0x30,0x31,0x30,0x0D,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20
};
static const uint8_t DI_SHA384[] = {
	0x30,0x41,0x30,0x0D,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02,0x05,0x00,0x04,0x30
};
static const uint8_t DI_SHA512[] = {
	0x30,0x51,0x30,0x0D,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03,0x05,0x00,0x04,0x40
};

typedef struct {
	const uint8_t *der;
	uint32_t der_len;
	uint32_t tbs_off, tbs_len;		/* total TLV range */
	uint32_t sig_oid_off, sig_oid_len;
	int sig_hash;				/* HASH_* or 0 */
	int sig_is_ec;
	uint32_t sig_off, sig_len;		/* signature bytes */
	uint32_t issuer_off, issuer_len;	/* total TLV of Name */
	uint32_t subject_off, subject_len;
	uint32_t spki_off, spki_len;		/* total TLV */
	uint32_t san_off, san_len;
	int has_san;
	uint32_t cn_off, cn_len;
	int has_cn;
} cert_info_t;

typedef struct {
	int is_rsa;
	int is_ec;
	uint32_t curve_bits;			/* 256 / 384 for EC */
	uint32_t mod_off, mod_len;		/* into the cert DER */
	uint32_t exp_val;
	uint8_t ec_point[133];
	uint32_t ec_len;
} pubkey_t;

/* ---------------- DER reader ---------------- */

typedef struct {
	const uint8_t *d;
	uint32_t len;	/* end bound (exclusive) */
	uint32_t pos;
} der_t;

static int der_read(der_t *r, uint8_t *tag_out, uint32_t *content_off,
		    uint32_t *content_len)
{
	uint8_t tag;
	uint32_t first;
	uint32_t length = 0;
	uint32_t i;

	if (r->pos >= r->len)
		return -1;
	tag = r->d[r->pos++];
	if ((tag & 0x1F) == 0x1F) {
		/* multi-byte tag: skip continuation bytes */
		while (r->pos < r->len && (r->d[r->pos] & 0x80))
			r->pos++;
		if (r->pos >= r->len)
			return -1;
		r->pos++;
	}
	if (r->pos >= r->len)
		return -1;
	first = r->d[r->pos++];
	if (first & 0x80) {
		uint32_t n = first & 0x7F;
		if (n == 0 || n > 4 || r->pos + n > r->len)
			return -1;
		for (i = 0; i < n; i++)
			length = (length << 8) | r->d[r->pos++];
	} else {
		length = first;
	}
	if (length > r->len - r->pos)
		return -1;
	*tag_out = tag;
	*content_off = r->pos;
	*content_len = length;
	r->pos += length;
	return 0;
}

static der_t der_view(const uint8_t *d, uint32_t content_off,
		      uint32_t content_len)
{
	der_t r;
	r.d = d;
	r.len = content_off + content_len;
	r.pos = content_off;
	return r;
}

static int oid_eq(const uint8_t *der, uint32_t off, uint32_t len,
		  const uint8_t *expected, uint32_t elen)
{
	return len == elen && memcmp(der + off, expected, len) == 0;
}

static int oid_is(const uint8_t *der, uint32_t off, uint32_t len,
		  const uint8_t *expected, uint32_t elen)
{
	return oid_eq(der, off, len, expected, elen);
}

/* ---------------- certificate parsing ---------------- */

static void parse_san_value(const uint8_t *der, uint32_t off, uint32_t len,
			    cert_info_t *info)
{
	der_t r = der_view(der, off, len);
	uint8_t tag;
	uint32_t coff, clen;
	der_t seq;

	if (der_read(&r, &tag, &coff, &clen) < 0 || tag != 0x30)
		return;
	seq = der_view(der, coff, clen);
	while (seq.pos < seq.len) {
		if (der_read(&seq, &tag, &coff, &clen) < 0)
			return;
		if (tag == 0x82) {	/* dNSName [2] IA5String */
			info->san_off = coff;
			info->san_len = clen;
			info->has_san = 1;
			return;
		}
	}
}

static void parse_cn_from_subject(cert_info_t *info)
{
	const uint8_t *der = info->der;
	der_t r = der_view(der, info->subject_off, info->subject_len);
	uint8_t tag;
	uint32_t coff, clen;
	der_t seq;

	if (der_read(&r, &tag, &coff, &clen) < 0 || tag != 0x30)
		return;
	seq = der_view(der, coff, clen);
	while (seq.pos < seq.len) {
		der_t set;
		if (der_read(&seq, &tag, &coff, &clen) < 0)
			return;
		if (tag != 0x31)
			continue;
		set = der_view(der, coff, clen);
		while (set.pos < set.len) {
			der_t atv;
			uint32_t o_off, o_len, v_off, v_len;
			uint8_t t2;
			if (der_read(&set, &t2, &o_off, &o_len) < 0 || t2 != 0x30)
				return;
			atv = der_view(der, o_off, o_len);
			if (der_read(&atv, &t2, &v_off, &v_len) < 0 || t2 != 0x06)
				return;
			if (oid_is(der, v_off, v_len, OID_CN, sizeof(OID_CN))) {
				uint8_t vt;
				if (der_read(&atv, &vt, &v_off, &v_len) < 0)
					return;
				info->cn_off = v_off;
				info->cn_len = v_len;
				info->has_cn = 1;
				return;
			}
			/* skip the value TLV */
			if (der_read(&atv, &t2, &v_off, &v_len) < 0)
				return;
		}
	}
}

static int cert_parse(const uint8_t *der, uint32_t len, cert_info_t *info)
{
	der_t r;
	der_t top;
	der_t tbs;
	uint8_t tag;
	uint32_t coff, clen;
	uint32_t start;

	memset(info, 0, sizeof(*info));
	info->der = der;
	info->der_len = len;

	r.d = der;
	r.len = len;
	r.pos = 0;
	if (der_read(&r, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	top = der_view(der, coff, clen);

	/* tbsCertificate */
	start = top.pos;
	if (der_read(&top, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	info->tbs_off = start;
	info->tbs_len = top.pos - start;
	tbs = der_view(der, coff, clen);

	/* signatureAlgorithm */
	if (der_read(&top, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	{
		der_t sa = der_view(der, coff, clen);
		if (der_read(&sa, &tag, &info->sig_oid_off,
			     &info->sig_oid_len) < 0 || tag != 0x06)
			return -1;
	}
	/* signatureValue BIT STRING */
	if (der_read(&top, &tag, &coff, &clen) < 0 || tag != 0x03)
		return -1;
	if (clen < 1 || der[coff] != 0)
		return -1;
	info->sig_off = coff + 1;
	info->sig_len = clen - 1;

	/* classify signature algorithm */
	if (oid_is(der, info->sig_oid_off, info->sig_oid_len,
		   OID_SHA256_RSA, sizeof(OID_SHA256_RSA))) {
		info->sig_hash = HASH_SHA256;
	} else if (oid_is(der, info->sig_oid_off, info->sig_oid_len,
			   OID_SHA384_RSA, sizeof(OID_SHA384_RSA))) {
		info->sig_hash = HASH_SHA384;
	} else if (oid_is(der, info->sig_oid_off, info->sig_oid_len,
			   OID_SHA512_RSA, sizeof(OID_SHA512_RSA))) {
		info->sig_hash = HASH_SHA512;
	} else if (oid_is(der, info->sig_oid_off, info->sig_oid_len,
			   OID_ECDSA_SHA256, sizeof(OID_ECDSA_SHA256))) {
		info->sig_hash = HASH_SHA256;
		info->sig_is_ec = 1;
	} else if (oid_is(der, info->sig_oid_off, info->sig_oid_len,
			   OID_ECDSA_SHA384, sizeof(OID_ECDSA_SHA384))) {
		info->sig_hash = HASH_SHA384;
		info->sig_is_ec = 1;
	} else if (oid_is(der, info->sig_oid_off, info->sig_oid_len,
			   OID_ECDSA_SHA512, sizeof(OID_ECDSA_SHA512))) {
		info->sig_hash = HASH_SHA512;
		info->sig_is_ec = 1;
	}

	/* TBSCertificate fields */
	{
		der_t probe = tbs;
		uint8_t ptag;
		uint32_t poff, plen;
		if (der_read(&probe, &ptag, &poff, &plen) == 0 && ptag == 0xA0)
			tbs = probe;	/* skip [0] version */
	}
	/* serialNumber */
	if (der_read(&tbs, &tag, &coff, &clen) < 0 || tag != 0x02)
		return -1;
	/* signature (inner) */
	if (der_read(&tbs, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	/* issuer */
	start = tbs.pos;
	if (der_read(&tbs, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	info->issuer_off = start;
	info->issuer_len = tbs.pos - start;
	/* validity */
	if (der_read(&tbs, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	/* subject */
	start = tbs.pos;
	if (der_read(&tbs, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	info->subject_off = start;
	info->subject_len = tbs.pos - start;
	/* subjectPublicKeyInfo */
	start = tbs.pos;
	if (der_read(&tbs, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	info->spki_off = start;
	info->spki_len = tbs.pos - start;

	/* optional fields: look for [3] extensions */
	while (tbs.pos < tbs.len) {
		if (der_read(&tbs, &tag, &coff, &clen) < 0)
			break;
		if (tag != 0xA3)
			continue;
		{
			der_t ext_wrap = der_view(der, coff, clen);
			der_t exts;
			if (der_read(&ext_wrap, &tag, &coff, &clen) < 0 ||
			    tag != 0x30)
				break;
			exts = der_view(der, coff, clen);
			while (exts.pos < exts.len) {
				der_t ext;
				uint32_t e_oid_off, e_oid_len;
				uint8_t etag;
				if (der_read(&exts, &etag, &coff, &clen) < 0 ||
				    etag != 0x30)
					break;
				ext = der_view(der, coff, clen);
				if (der_read(&ext, &etag, &e_oid_off,
					     &e_oid_len) < 0 || etag != 0x06)
					break;
				/* optional critical BOOLEAN, then value */
				{
					der_t probe = ext;
					uint32_t poff, plen;
					uint8_t ptag;
					if (der_read(&probe, &ptag, &poff,
						     &plen) == 0 && ptag == 0x01)
						ext = probe;
				}
				{
					uint32_t v_off, v_len;
					uint8_t vtag;
					if (der_read(&ext, &vtag, &v_off,
						     &v_len) < 0 || vtag != 0x04)
						continue;
					if (oid_is(der, e_oid_off, e_oid_len,
						   OID_SAN, sizeof(OID_SAN)))
						parse_san_value(der, v_off, v_len,
								info);
				}
			}
		}
		break;
	}

	parse_cn_from_subject(info);
	return 0;
}

/* ---------------- public key parsing ---------------- */

static int parse_spki(const cert_info_t *info, pubkey_t *pk)
{
	const uint8_t *der = info->der;
	der_t r = der_view(der, info->spki_off, info->spki_len);
	uint8_t tag;
	uint32_t coff, clen;
	der_t spki;
	der_t alg;
	uint32_t alg_oid_off, alg_oid_len;
	uint32_t param_off = 0, param_len = 0;
	uint8_t param_tag = 0;
	uint32_t key_off, key_len;

	memset(pk, 0, sizeof(*pk));
	/* spki_off points at the SEQUENCE tag; re-read it as a TLV */
	r.pos = info->spki_off;
	if (der_read(&r, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	spki = der_view(der, coff, clen);

	/* algorithm identifier */
	if (der_read(&spki, &tag, &coff, &clen) < 0 || tag != 0x30)
		return -1;
	alg = der_view(der, coff, clen);
	if (der_read(&alg, &tag, &alg_oid_off, &alg_oid_len) < 0 || tag != 0x06)
		return -1;
	if (alg.pos < alg.len) {
		if (der_read(&alg, &param_tag, &param_off, &param_len) < 0)
			return -1;
	}
	/* subjectPublicKey BIT STRING */
	if (der_read(&spki, &tag, &key_off, &key_len) < 0 || tag != 0x03)
		return -1;
	if (key_len < 1 || der[key_off] != 0)
		return -1;
	key_off += 1;
	key_len -= 1;

	if (oid_is(der, alg_oid_off, alg_oid_len, OID_RSA_ENC,
		   sizeof(OID_RSA_ENC))) {
		der_t kr;
		der_t fields;
		uint32_t m_off, m_len, e_off, e_len;
		uint32_t i;
		pk->is_rsa = 1;
		kr.d = der;
		kr.len = key_off + key_len;
		kr.pos = key_off;
		if (der_read(&kr, &tag, &coff, &clen) < 0 || tag != 0x30)
			return -1;
		fields = der_view(der, coff, clen);
		if (der_read(&fields, &tag, &m_off, &m_len) < 0 || tag != 0x02)
			return -1;
		if (der_read(&fields, &tag, &e_off, &e_len) < 0 || tag != 0x02)
			return -1;
		while (m_len > 0 && der[m_off] == 0) {
			m_off++;
			m_len--;
		}
		pk->mod_off = m_off;
		pk->mod_len = m_len;
		while (e_len > 0 && der[e_off] == 0) {
			e_off++;
			e_len--;
		}
		if (e_len > 4)
			return -2;
		pk->exp_val = 0;
		for (i = 0; i < e_len; i++)
			pk->exp_val = (pk->exp_val << 8) | der[e_off + i];
		return 0;
	}

	if (oid_is(der, alg_oid_off, alg_oid_len, OID_EC_KEY,
		   sizeof(OID_EC_KEY))) {
		pk->is_ec = 1;
		if (param_tag != 0x06)
			return -2;
		if (oid_is(der, param_off, param_len, OID_P256,
			   sizeof(OID_P256)))
			pk->curve_bits = 256;
		else if (oid_is(der, param_off, param_len, OID_P384,
				sizeof(OID_P384)))
			pk->curve_bits = 384;
		else
			return -2;
		if (key_len > sizeof(pk->ec_point))
			return -2;
		memcpy(pk->ec_point, der + key_off, key_len);
		pk->ec_len = key_len;
		return 0;
	}

	return -2;	/* unsupported key type */
}

/* ---------------- RSA verification ---------------- */

static int rsa_verify_digest(const pubkey_t *pk, const uint8_t *pk_der,
			     const uint8_t *sig, uint32_t sig_len,
			     int hash_alg, const uint8_t *digest,
			     uint32_t digest_len)
{
	Big mod_big, sig_big, res_big;
	uint8_t em[512];
	uint32_t k;
	uint32_t i;
	const uint8_t *prefix;
	uint32_t prefix_len;

	if (!pk->is_rsa || pk->mod_len == 0 || pk->mod_len > sizeof(em))
		return -1;
	k = pk->mod_len;
	big_from_be(&mod_big, pk_der + pk->mod_off, pk->mod_len);
	big_from_be(&sig_big, sig, sig_len);
	big_modexp_small(&sig_big, pk->exp_val, &mod_big, &res_big);
	big_to_be(&res_big, em, k);

	if (k < 2 || em[0] != 0x00 || em[1] != 0x01)
		return -1;
	i = 2;
	while (i < k && em[i] == 0xFF)
		i++;
	if (i < 10 || i >= k || em[i] != 0x00)
		return -1;
	i++;
	switch (hash_alg) {
	case HASH_SHA256:
		prefix = DI_SHA256;
		prefix_len = sizeof(DI_SHA256);
		break;
	case HASH_SHA384:
		prefix = DI_SHA384;
		prefix_len = sizeof(DI_SHA384);
		break;
	case HASH_SHA512:
		prefix = DI_SHA512;
		prefix_len = sizeof(DI_SHA512);
		break;
	default:
		return -1;
	}
	if (k - i != prefix_len + digest_len)
		return -1;
	if (memcmp(em + i, prefix, prefix_len) != 0)
		return -1;
	if (memcmp(em + i + prefix_len, digest, digest_len) != 0)
		return -1;
	return 0;
}

static int verify_child_signature(const cert_info_t *child,
				  const cert_info_t *parent)
{
	pubkey_t pk;
	int prc;
	uint8_t digest[64];
	uint32_t digest_len;

	if (child->sig_is_ec)
		return X509_ERR_UNSUPPORTED;
	if (child->sig_hash == 0)
		return X509_ERR_UNSUPPORTED;

	prc = parse_spki(parent, &pk);
	DBG("[dbg] verify_child hash=%d ec=%d spki_rc=%d is_rsa=%d mod_len=%u exp=%u sig_len=%u\n",
	    child->sig_hash, child->sig_is_ec, prc, pk.is_rsa, pk.mod_len,
	    pk.exp_val, child->sig_len);
	if (prc == -2)
		return X509_ERR_UNSUPPORTED;
	if (prc < 0)
		return X509_ERR_CHAIN;
	if (!pk.is_rsa)
		return X509_ERR_UNSUPPORTED;

	switch (child->sig_hash) {
	case HASH_SHA256:
		sha256_oneshot(child->der + child->tbs_off, child->tbs_len,
			       digest);
		digest_len = 32;
		break;
	case HASH_SHA384:
		sha384_oneshot(child->der + child->tbs_off, child->tbs_len,
			       digest);
		digest_len = 48;
		break;
	default:
		sha512_oneshot(child->der + child->tbs_off, child->tbs_len,
			       digest);
		digest_len = 64;
		break;
	}
	{
		int vrc = rsa_verify_digest(&pk, parent->der,
					    child->der + child->sig_off,
					    child->sig_len, child->sig_hash,
					    digest, digest_len);
		DBG("[dbg] rsa_verify rc=%d\n", vrc);
		if (vrc < 0)
			return X509_ERR_CHAIN;
	}
	return X509_OK;
}

/* ---------------- hostname matching ---------------- */

static char lower_c(char c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c - 'A' + 'a');
	return c;
}

static int ci_equal_range(const uint8_t *a, uint32_t alen,
			  const char *b, uint32_t blen)
{
	uint32_t i;
	if (alen != blen)
		return 0;
	for (i = 0; i < alen; i++) {
		if (lower_c((char)a[i]) != lower_c(b[i]))
			return 0;
	}
	return 1;
}

static int hostname_matches(const cert_info_t *leaf, const char *host,
			    uint32_t host_len)
{
	const uint8_t *pattern;
	uint32_t plen;

	if (leaf->has_san) {
		pattern = leaf->der + leaf->san_off;
		plen = leaf->san_len;
	} else if (leaf->has_cn) {
		pattern = leaf->der + leaf->cn_off;
		plen = leaf->cn_len;
	} else {
		return 0;
	}
	if (plen >= 2 && pattern[0] == '*' && pattern[1] == '.') {
		/* wildcard: one label + suffix */
		uint32_t suffix_len = plen - 1;	/* includes leading '.' */
		uint32_t i;
		if (host_len <= suffix_len)
			return 0;
		for (i = 0; i < host_len - suffix_len; i++) {
			if (host[i] == '.')
				return 0;
		}
		return ci_equal_range((const uint8_t *)host +
				      (host_len - suffix_len),
				      suffix_len, (const char *)pattern + 1,
				      suffix_len);
	}
	return ci_equal_range(pattern, plen, host, host_len);
}

/* ---------------- chain building ---------------- */

static int der_in_roots(const uint8_t *der, uint32_t len)
{
	uint32_t i;
	for (i = 0; i < MOZILLA_ROOT_COUNT; i++) {
		if (mozilla_root_lengths[i] == len &&
		    memcmp(mozilla_roots_blob + mozilla_root_offsets[i],
			   der, len) == 0)
			return 1;
	}
	return 0;
}

static int names_equal(const cert_info_t *a, uint32_t a_off, uint32_t a_len,
		       const cert_info_t *b, uint32_t b_off, uint32_t b_len)
{
	return a_len == b_len &&
		memcmp(a->der + a_off, b->der + b_off, a_len) == 0;
}

/* A presented cross-signed root is equivalent to a trust anchor when
 * a store root has the same subject name and the same public key
 * (SPKI bytes) - the signatures made with that key are then trusted
 * without needing the cross-signature's issuer to be in the store. */
static int is_anchor_equivalent(const cert_info_t *cand)
{
	uint32_t i;
	for (i = 0; i < MOZILLA_ROOT_COUNT; i++) {
		cert_info_t root;
		const uint8_t *root_der =
			mozilla_roots_blob + mozilla_root_offsets[i];
		if (cert_parse(root_der, mozilla_root_lengths[i], &root) < 0)
			continue;
		if (names_equal(cand, cand->subject_off, cand->subject_len,
				&root, root.subject_off, root.subject_len) &&
		    cand->spki_len == root.spki_len &&
		    memcmp(cand->der + cand->spki_off,
			   root_der + root.spki_off, cand->spki_len) == 0)
			return 1;
	}
	return 0;
}

int x509_verify_chain(const uint8_t *certs_storage,
		      const uint32_t *cert_lens, uint32_t cert_count,
		      const char *host, uint32_t host_len)
{
	cert_info_t cur;
	const uint8_t *cur_der;
	uint32_t cur_len;
	uint32_t cur_idx;
	int depth;

	if (cert_count == 0)
		return X509_ERR_CHAIN;
	cur_der = certs_storage;
	cur_len = cert_lens[0];
	cur_idx = 0;
	if (cert_parse(cur_der, cur_len, &cur) < 0)
		return X509_ERR_PARSE;
	if (!hostname_matches(&cur, host, host_len))
		return X509_ERR_HOSTNAME;

	for (depth = 0; depth < 8; depth++) {
		int self_signed =
			names_equal(&cur, cur.issuer_off, cur.issuer_len,
				    &cur, cur.subject_off, cur.subject_len);
		cert_info_t parent;
		const uint8_t *parent_der = (const uint8_t *)0;
		uint32_t parent_len = 0;
		uint32_t parent_idx = 0xFFFFFFFFu;
		int parent_is_root = 0;
		int found = 0;
		uint32_t i;
		int rc;

		if (self_signed) {
			if (!der_in_roots(cur_der, cur_len) &&
			    !is_anchor_equivalent(&cur))
				return X509_ERR_CHAIN;
			rc = verify_child_signature(&cur, &cur);
			return rc == X509_OK ? X509_OK : X509_ERR_CHAIN;
		}

		/* search presented certs */
		for (i = 0; i < cert_count && !found; i++) {
			cert_info_t cand;
			const uint8_t *cand_der =
				certs_storage + i * TLS_CERT_MAX_SIZE;
			if (i == cur_idx)
				continue;
			if (cert_parse(cand_der, cert_lens[i], &cand) < 0)
				continue;
			if (names_equal(&cand, cand.subject_off,
					cand.subject_len,
					&cur, cur.issuer_off,
					cur.issuer_len)) {
				parent = cand;
				parent_der = cand_der;
				parent_len = cert_lens[i];
				parent_idx = i;
				found = 1;
				if (is_anchor_equivalent(&cand))
					parent_is_root = 1;
			}
		}
		/* search trust store */
		if (!found) {
			for (i = 0; i < MOZILLA_ROOT_COUNT && !found; i++) {
				const uint8_t *root_der =
					mozilla_roots_blob +
					mozilla_root_offsets[i];
				cert_info_t cand;
				if (cert_parse(root_der,
					       mozilla_root_lengths[i],
					       &cand) < 0)
					continue;
				if (names_equal(&cand, cand.subject_off,
						cand.subject_len,
						&cur, cur.issuer_off,
						cur.issuer_len)) {
					parent = cand;
					parent_der = root_der;
					parent_len = mozilla_root_lengths[i];
					parent_is_root = 1;
					found = 1;
				}
			}
		}
		DBG("[dbg] depth=%d self=%d found=%d root=%d idx=%u\n", depth,
		    self_signed, found, parent_is_root, parent_idx);
		if (!found)
			return X509_ERR_CHAIN;

		rc = verify_child_signature(&cur, &parent);
		DBG("[dbg] depth=%d verify rc=%d\n", depth, rc);
		if (rc != X509_OK)
			return rc;
		if (parent_is_root)
			return X509_OK;
		cur = parent;
		cur_der = parent_der;
		cur_len = parent_len;
		cur_idx = parent_idx;
	}
	return X509_ERR_CHAIN;
}

int x509_verify_ske_signature(const uint8_t *leaf_der, uint32_t leaf_len,
			      uint16_t sigalg,
			      const uint8_t *sig, uint32_t sig_len,
			      const uint8_t *data, uint32_t data_len)
{
	cert_info_t leaf;
	pubkey_t pk;
	uint8_t digest[32];

	if (sigalg != 0x0403)	/* rsa_pkcs1_sha256 */
		return X509_ERR_UNSUPPORTED;
	if (cert_parse(leaf_der, leaf_len, &leaf) < 0)
		return X509_ERR_PARSE;
	if (parse_spki(&leaf, &pk) < 0 || !pk.is_rsa)
		return X509_ERR_UNSUPPORTED;
	sha256_oneshot(data, data_len, digest);
	if (rsa_verify_digest(&pk, leaf_der, sig, sig_len, HASH_SHA256,
			      digest, 32) < 0)
		return X509_ERR_CHAIN;
	return X509_OK;
}
