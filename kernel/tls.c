/* WinFromRust OS - TLS 1.2 client.
 *
 * One cipher suite: TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256 (0xC02F)
 * with X25519 key exchange. Certificate chains are verified with
 * kernel/x509.c against the embedded Mozilla root store
 * (kernel/roots.bin). Records are AES-128-GCM with explicit
 * sequence-number nonces. See include/tls.h for error codes. */
#include <kernel.h>
#include <pit.h>
#include <net.h>
#include <tls.h>
#include <crypto.h>
#include <bigint.h>
#include <x25519.h>
#include <x509.h>

#define TLS_ERR_TIMEOUT   (-120)
#define TLS_ERR_CHAIN     (-121)
#define TLS_ERR_HOSTNAME  (-122)
#define TLS_ERR_UNSUPP    (-123)
#define TLS_ERR_ALERT     (-124)
#define TLS_ERR_VERIFY    (-125)
#define TLS_ERR_MALFORMED (-126)
#define TLS_ERR_BUFFER    (-127)

#define HS_BUF_SIZE 16384u
#define RECV_BUF_SIZE 20480u

static uint8_t tls_recv_buf[RECV_BUF_SIZE];
static uint8_t hs_buf[HS_BUF_SIZE];
static uint32_t hs_len;
static uint32_t hs_pos;
static uint8_t certs_storage[TLS_CERT_MAX_COUNT][TLS_CERT_MAX_SIZE];
static uint32_t cert_lens[TLS_CERT_MAX_COUNT];
static uint32_t cert_count;

static uint8_t client_random[32];
static uint8_t server_random[32];
static uint8_t eph_priv[32];
static uint8_t eph_pub[32];
static uint8_t server_pub[32];
static uint8_t ske_params[256];
static uint32_t ske_params_len;
static uint8_t ske_sig[512];
static uint32_t ske_sig_len;
static uint16_t ske_sigalg;

static uint8_t master_secret[48];
static uint8_t client_key[16];
static uint8_t server_key[16];
static uint8_t client_iv[4];
static uint8_t server_iv[4];
static uint64_t client_seq;
static uint64_t server_seq;

static sha256_ctx hs_hash;

static uint8_t tx_record[4096];
static uint8_t app_plain[HS_BUF_SIZE];
static uint32_t last_plain_len;

static int got_server_hello;
static int got_cert;
static int got_ske;
static int got_done;
static uint16_t chosen_cipher;

static uint32_t rng_state = 0;

/* ---------------- small helpers ---------------- */

static void put16be(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void put64be_mem(uint8_t *p, uint64_t v)
{
	uint8_t tmp[8];
	uint32_t i;
	memcpy(tmp, &v, 8);	/* little-endian host */
	for (i = 0; i < 8; i++)
		p[i] = tmp[7 - i];
}

static uint16_t get16be(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get24be(const uint8_t *p)
{
	return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static void log_tls(const char *msg)
{
	serial_write_string("[TLS] ");
	serial_write_string(msg);
	serial_write_string("\n");
}

static uint32_t rng_next32(void)
{
	uint32_t x = rng_state;
	if (x == 0) {
		uint32_t lo, hi;
		__asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
		rng_state = lo ^ hi ^ pit_get_ticks() ^ 0x9E3779B9u;
		if (rng_state == 0)
			rng_state = 0x1234567u;
		x = rng_state;
	}
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x;
	return x;
}

static void rand_bytes(uint8_t *out, uint32_t len)
{
	uint32_t i = 0;
	while (i < len) {
		uint32_t word = rng_next32();
		uint32_t j;
		for (j = 0; j < 4 && i < len; j++, i++)
			out[i] = (uint8_t)(word >> (8 * j));
	}
}

static int tls_fail(int code)
{
	net_tcp_close_graceful();
	return code;
}

/* ---------------- record layer ---------------- */

/* Wait for one complete TLS record in the TCP stream. On success the
 * record payload is at net_tcp_recv_buffer()+5; the caller must
 * net_tcp_consume(5 + payload_len) when done. Returns 0 ok,
 * -1 timeout, -2 connection closed, -3 malformed length. */
static int stream_read_record(uint8_t *type_out, uint32_t timeout_ticks)
{
	uint32_t start = pit_get_ticks();
	for (;;) {
		uint32_t len;
		uint8_t *buf = (uint8_t *)net_tcp_recv_buffer(&len);
		if (len >= 5) {
			uint32_t plen = get16be(buf + 3);
			if (plen > 18432)
				return -3;
			if (len >= 5 + plen) {
				*type_out = buf[0];
				return 0;
			}
		}
		if (net_tcp_error_state())
			return -2;
		if (net_tcp_finished())
			return -2;
		if ((uint32_t)(pit_get_ticks() - start) > timeout_ticks)
			return -1;
		net_tcp_poll();
	}
}

static void send_record(uint8_t type, const uint8_t *data, uint32_t len,
			int encrypt)
{
	uint32_t total;

	tx_record[0] = type;
	tx_record[1] = 0x03;
	tx_record[2] = 0x03;
	if (!encrypt) {
		put16be(tx_record + 3, (uint16_t)len);
		memcpy(tx_record + 5, data, len);
		total = 5 + len;
	} else {
		uint8_t seqbe[8];
		uint8_t aad[13];
		uint8_t nonce[12];
		uint8_t tag[16];
		put64be_mem(seqbe, client_seq);
		memcpy(aad, seqbe, 8);
		aad[8] = type;
		aad[9] = 0x03;
		aad[10] = 0x03;
		put16be(aad + 11, (uint16_t)len);
		memcpy(nonce, client_iv, 4);
		memcpy(nonce + 4, seqbe, 8);
		aes128_gcm_encrypt(client_key, nonce, aad, 13, data, len,
				   tx_record + 13, tag);
		memcpy(tx_record + 13 + len, tag, 16);
		put16be(tx_record + 3, (uint16_t)(8 + len + 16));
		total = 5 + 8 + len + 16;
		client_seq++;
	}
	net_tcp_send_data(tx_record, total);
}

/* Read one encrypted record, decrypt into app_plain (last_plain_len).
 * Returns 0 ok, 1 = close_notify alert, negative TLS errors. */
static int recv_encrypted_record(uint8_t *type_out, uint32_t timeout)
{
	uint8_t rtype;
	uint32_t len;
	uint32_t plen;
	uint32_t plain_len;
	uint8_t *buf;
	uint8_t seqbe[8];
	uint8_t aad[13];
	uint8_t nonce[12];
	int rc;

	rc = stream_read_record(&rtype, timeout);
	if (rc < 0)
		return rc == -1 ? TLS_ERR_TIMEOUT :
			rc == -2 ? TLS_ERR_TIMEOUT : TLS_ERR_MALFORMED;
	buf = (uint8_t *)net_tcp_recv_buffer(&len);
	plen = get16be(buf + 3);
	if (plen < 24 || plen > HS_BUF_SIZE + 24) {
		net_tcp_consume(5 + plen);
		return TLS_ERR_MALFORMED;
	}
	plain_len = plen - 24;
	put64be_mem(seqbe, server_seq);
	memcpy(aad, seqbe, 8);
	aad[8] = rtype;
	aad[9] = 0x03;
	aad[10] = 0x03;
	put16be(aad + 11, (uint16_t)plain_len);
	memcpy(nonce, server_iv, 4);
	memcpy(nonce + 4, buf + 5, 8);	/* explicit nonce */
	rc = aes128_gcm_decrypt(server_key, nonce, aad, 13, buf + 13,
				plain_len, app_plain, buf + 13 + plain_len);
	net_tcp_consume(5 + plen);
	if (rc < 0)
		return TLS_ERR_VERIFY;
	server_seq++;
	*type_out = rtype;
	last_plain_len = plain_len;
	if (rtype == 21) {
		if (plain_len >= 2 && app_plain[0] == 0 && app_plain[1] == 0)
			return 1;	/* close_notify */
		serial_write_string("[TLS] alert level=");
		serial_write_char((char)('0' + (plain_len > 0 && app_plain[0] <= 9 ?
					       app_plain[0] : (uint8_t)'?')));
		serial_write_string(" desc=");
		if (plain_len > 1 && app_plain[1] < 100) {
			char d[4];
			int n = 0;
			uint32_t v = app_plain[1];
			if (v == 0)
				d[n++] = '0';
			while (v > 0 && n < 3) {
				d[n++] = (char)('0' + (v % 10));
				v /= 10;
			}
			while (n > 0)
				serial_write_char(d[--n]);
		}
		serial_write_string("\n");
		return TLS_ERR_ALERT;
	}
	return 0;
}

/* ---------------- handshake message parsing ---------------- */

static int process_handshake_messages(void)
{
	while (hs_len - hs_pos >= 4) {
		uint8_t mtype = hs_buf[hs_pos];
		uint32_t mlen = get24be(hs_buf + hs_pos + 1);
		const uint8_t *body;

		if (hs_len - hs_pos < 4 + mlen)
			break;	/* incomplete: wait for more records */
		body = hs_buf + hs_pos + 4;

		switch (mtype) {
		case 2: {	/* ServerHello */
			uint32_t off;
			if (mlen < 38)
				return TLS_ERR_MALFORMED;
			if (body[0] != 0x03 || body[1] != 0x03)
				return TLS_ERR_UNSUPP;
			memcpy(server_random, body + 2, 32);
			off = 34;
			off += 1 + body[off];	/* session id */
			if (off + 3 > mlen)
				return TLS_ERR_MALFORMED;
			chosen_cipher = get16be(body + off);
			if (chosen_cipher != 0xC02F)
				return TLS_ERR_UNSUPP;
			got_server_hello = 1;
			break;
		}
		case 11: {	/* Certificate */
			uint32_t off = 3;
			uint32_t list_len;
			if (mlen < 3)
				return TLS_ERR_MALFORMED;
			list_len = get24be(body);
			if (list_len + 3 != mlen && list_len + 3 > mlen)
				return TLS_ERR_MALFORMED;
			cert_count = 0;
			while (off + 3 <= mlen) {
				uint32_t clen = get24be(body + off);
				off += 3;
				if (off + clen > mlen)
					return TLS_ERR_MALFORMED;
				if (cert_count >= TLS_CERT_MAX_COUNT)
					return TLS_ERR_UNSUPP;
				if (clen > TLS_CERT_MAX_SIZE)
					return TLS_ERR_BUFFER;
				memcpy(certs_storage[cert_count], body + off, clen);
				cert_lens[cert_count] = clen;
				cert_count++;
				off += clen;
			}
			got_cert = 1;
			break;
		}
		case 12: {	/* ServerKeyExchange (ECDHE) */
			uint32_t pub_len;
			uint32_t sig_len;
			if (mlen < 1 + 2 + 1 + 32 + 2 + 2)
				return TLS_ERR_MALFORMED;
			if (body[0] != 3)	/* not named_curve */
				return TLS_ERR_UNSUPP;
			if (get16be(body + 1) != 29)	/* not X25519 */
				return TLS_ERR_UNSUPP;
			pub_len = body[3];
			if (pub_len != 32)
				return TLS_ERR_UNSUPP;
			if (mlen < 4 + pub_len + 4)
				return TLS_ERR_MALFORMED;
			memcpy(server_pub, body + 4, 32);
			ske_sigalg = get16be(body + 4 + pub_len);
			sig_len = get16be(body + 4 + pub_len + 2);
			if (4 + pub_len + 2 + 2 + sig_len > mlen)
				return TLS_ERR_MALFORMED;
			memcpy(ske_params, body, 4 + pub_len);
			ske_params_len = 4 + pub_len;
			if (sig_len > sizeof(ske_sig))
				return TLS_ERR_BUFFER;
			memcpy(ske_sig, body + 4 + pub_len + 4, sig_len);
			ske_sig_len = sig_len;
			got_ske = 1;
			break;
		}
		case 14:	/* ServerHelloDone */
			got_done = 1;
			break;
		default:
			/* CertificateRequest (13) and others: ignore. */
			break;
		}
		hs_pos += 4 + mlen;
	}
	return 0;
}

/* ---------------- ClientHello ---------------- */

static uint32_t build_client_hello(const char *host, uint32_t host_len,
				   uint8_t *out)
{
	uint32_t pos = 0;
	uint32_t ext_start;
	uint32_t ext_len;

	out[pos++] = 1;			/* handshake type */
	out[pos++] = 0; out[pos++] = 0; out[pos++] = 0;	/* length later */
	out[pos++] = 0x03; out[pos++] = 0x03;
	memcpy(out + pos, client_random, 32);
	pos += 32;
	out[pos++] = 0;			/* session id len */
	put16be(out + pos, 2); pos += 2;
	out[pos++] = 0xC0; out[pos++] = 0x2F;	/* ECDHE-RSA-AES128-GCM */
	out[pos++] = 1;			/* compression methods len */
	out[pos++] = 0;

	ext_start = pos;
	out[pos++] = 0; out[pos++] = 0;	/* extensions len later */

	/* server_name (0) */
	{
		uint32_t name_list_len = 1 + 2 + host_len;
		put16be(out + pos, 0); pos += 2;
		put16be(out + pos, (uint16_t)(name_list_len + 2)); pos += 2;
		put16be(out + pos, (uint16_t)name_list_len); pos += 2;
		out[pos++] = 0;
		put16be(out + pos, (uint16_t)host_len); pos += 2;
		memcpy(out + pos, host, host_len);
		pos += host_len;
	}
	/* supported_groups (10): X25519 only */
	put16be(out + pos, 10); pos += 2;
	put16be(out + pos, 4); pos += 2;
	put16be(out + pos, 2); pos += 2;
	put16be(out + pos, 29); pos += 2;
	/* ec_point_formats (11): uncompressed */
	put16be(out + pos, 11); pos += 2;
	put16be(out + pos, 2); pos += 2;
	out[pos++] = 1;
	out[pos++] = 0;
	/* signature_algorithms (13): rsa_pkcs1_sha256 */
	put16be(out + pos, 13); pos += 2;
	put16be(out + pos, 4); pos += 2;
	put16be(out + pos, 2); pos += 2;
	put16be(out + pos, 0x0403); pos += 2;

	ext_len = pos - (ext_start + 2);
	put16be(out + ext_start, (uint16_t)ext_len);
	out[1] = (uint8_t)((pos - 4) >> 16);
	out[2] = (uint8_t)((pos - 4) >> 8);
	out[3] = (uint8_t)(pos - 4);
	return pos;
}

/* ---------------- main fetch ---------------- */

int tls_fetch_raw(const char *host, uint32_t host_len,
		  const uint8_t ip[4], uint16_t port, const char *path,
		  char *out, uint32_t out_cap, uint32_t *out_raw_len)
{
	uint8_t hello[512];
	uint32_t hello_len;
	int rc;

	hs_len = 0;
	hs_pos = 0;
	cert_count = 0;
	got_server_hello = 0;
	got_cert = 0;
	got_ske = 0;
	got_done = 0;
	chosen_cipher = 0;
	client_seq = 0;
	server_seq = 0;
	last_plain_len = 0;
	*out_raw_len = 0;

	rand_bytes(client_random, 32);
	rand_bytes(eph_priv, 32);
	x25519_base(eph_pub, eph_priv);

	serial_write_string("[TLS] connecting to ");
	serial_write_string(host);
	serial_write_string("\n");

	rc = net_tcp_connect_ip(ip, port, (char *)tls_recv_buf,
				sizeof(tls_recv_buf));
	if (rc < 0)
		return TLS_ERR_TIMEOUT;

	hello_len = build_client_hello(host, host_len, hello);
	sha256_init(&hs_hash);
	sha256_update(&hs_hash, hello, hello_len);
	send_record(22, hello, hello_len, 0);
	log_tls("ClientHello sent");

	/* Receive the server flight (plaintext records). */
	while (!got_done) {
		uint8_t rtype;
		uint32_t rlen;
		uint32_t plen;
		uint8_t *buf;

		rc = stream_read_record(&rtype, 500);
		if (rc == -1)
			return tls_fail(TLS_ERR_TIMEOUT);
		if (rc == -2)
			return tls_fail(TLS_ERR_TIMEOUT);
		if (rc < 0)
			return tls_fail(TLS_ERR_MALFORMED);
		buf = (uint8_t *)net_tcp_recv_buffer(&rlen);
		plen = get16be(buf + 3);
		if (rtype == 22) {
			if (hs_len + plen > sizeof(hs_buf))
				return tls_fail(TLS_ERR_BUFFER);
			sha256_update(&hs_hash, buf + 5, plen);
			memcpy(hs_buf + hs_len, buf + 5, plen);
			hs_len += plen;
			net_tcp_consume(5 + plen);
			rc = process_handshake_messages();
			if (rc < 0)
				return tls_fail(rc);
		} else if (rtype == 21) {
			uint8_t *abuf = (uint8_t *)net_tcp_recv_buffer(&rlen);
			serial_write_string("[TLS] alert level=");
			if (plen >= 1) {
				char d[4];
				int n = 0;
				uint32_t v = abuf[5];
				if (v == 0)
					d[n++] = '0';
				while (v > 0 && n < 3) {
					d[n++] = (char)('0' + (v % 10));
					v /= 10;
				}
				while (n > 0)
					serial_write_char(d[--n]);
			}
			serial_write_string(" desc=");
			if (plen >= 2) {
				char d[4];
				int n = 0;
				uint32_t v = abuf[6];
				if (v == 0)
					d[n++] = '0';
				while (v > 0 && n < 3) {
					d[n++] = (char)('0' + (v % 10));
					v /= 10;
				}
				while (n > 0)
					serial_write_char(d[--n]);
			}
			serial_write_string("\n");
			return tls_fail(TLS_ERR_ALERT);
		} else {
			return tls_fail(TLS_ERR_MALFORMED);
		}
	}
	if (!got_server_hello || !got_cert || cert_count == 0 || !got_ske)
		return tls_fail(TLS_ERR_MALFORMED);
	log_tls("server flight received");

	/* Certificate chain + hostname. */
	rc = x509_verify_chain(&certs_storage[0][0], cert_lens, cert_count,
			       host, host_len);
	if (rc < 0) {
		log_tls("certificate verification FAILED");
		return tls_fail(rc);
	}
	log_tls("certificate chain OK");

	/* ServerKeyExchange signature with the leaf RSA key. */
	{
		static uint8_t ske_data[32 + 32 + 256];
		memcpy(ske_data, client_random, 32);
		memcpy(ske_data + 32, server_random, 32);
		memcpy(ske_data + 64, ske_params, ske_params_len);
		rc = x509_verify_ske_signature(certs_storage[0], cert_lens[0],
					       ske_sigalg, ske_sig, ske_sig_len,
					       ske_data,
					       64 + ske_params_len);
		if (rc < 0) {
			log_tls("ServerKeyExchange signature FAILED");
			return tls_fail(rc == X509_ERR_UNSUPPORTED ?
					TLS_ERR_UNSUPP : TLS_ERR_VERIFY);
		}
	}
	log_tls("ServerKeyExchange verified");

	/* Premaster (ECDHE) -> master secret -> key block. */
	{
		uint8_t shared[32];
		uint8_t premaster[34];
		uint8_t seed[64];
		uint8_t key_block[40];
		uint32_t i;
		int all_zero = 1;

		x25519(shared, eph_priv, server_pub);
		for (i = 0; i < 32; i++) {
			if (shared[i] != 0)
				all_zero = 0;
		}
		if (all_zero)
			return tls_fail(TLS_ERR_VERIFY);
		put16be(premaster, 32);
		memcpy(premaster + 2, shared, 32);
		memcpy(seed, client_random, 32);
		memcpy(seed + 32, server_random, 32);
		tls_prf_sha256(premaster, sizeof(premaster), "master secret",
			       seed, 64, master_secret, 48);
		memcpy(seed, server_random, 32);
		memcpy(seed + 32, client_random, 32);
		tls_prf_sha256(master_secret, 48, "key expansion", seed, 64,
			       key_block, sizeof(key_block));
		memcpy(client_key, key_block, 16);
		memcpy(server_key, key_block + 16, 16);
		memcpy(client_iv, key_block + 32, 4);
		memcpy(server_iv, key_block + 36, 4);
	}
	memset(eph_priv, 0, sizeof(eph_priv));

	/* ClientKeyExchange (X25519 public key, 1-byte length). */
	{
		uint8_t msg[4 + 1 + 32];
		msg[0] = 16;
		msg[1] = 0; msg[2] = 0; msg[3] = 33;
		msg[4] = 32;
		memcpy(msg + 5, eph_pub, 32);
		sha256_update(&hs_hash, msg, sizeof(msg));
		send_record(22, msg, sizeof(msg), 0);
	}

	/* ChangeCipherSpec. */
	{
		uint8_t ccs = 1;
		send_record(20, &ccs, 1, 0);
	}

	/* Client Finished. */
	{
		sha256_ctx copy = hs_hash;
		uint8_t digest[32];
		uint8_t verify_data[12];
		uint8_t finished[16];
		sha256_final(&copy, digest);
		tls_prf_sha256(master_secret, 48, "client finished", digest, 32,
			       verify_data, 12);
		finished[0] = 20;
		finished[1] = 0; finished[2] = 0; finished[3] = 12;
		memcpy(finished + 4, verify_data, 12);
		sha256_update(&hs_hash, finished, sizeof(finished));
		send_record(22, finished, sizeof(finished), 1);
	}
	log_tls("handshake flight sent, waiting server Finished");

	/* Server ChangeCipherSpec (plaintext). */
	{
		uint8_t rtype;
		uint32_t rlen;
		uint32_t plen;
		rc = stream_read_record(&rtype, 500);
		if (rc < 0)
			return tls_fail(TLS_ERR_TIMEOUT);
		if (rtype != 20)
			return tls_fail(TLS_ERR_MALFORMED);
		{
			uint8_t *buf = (uint8_t *)net_tcp_recv_buffer(&rlen);
			plen = get16be(buf + 3);
		}
		net_tcp_consume(5 + plen);
	}

	/* Server Finished (encrypted). */
	{
		uint8_t rtype;
		sha256_ctx copy;
		uint8_t digest[32];
		uint8_t expected[12];
		rc = recv_encrypted_record(&rtype, 500);
		if (rc != 0)
			return tls_fail(rc);
		if (rtype != 22 || last_plain_len != 16 ||
		    app_plain[0] != 20)
			return tls_fail(TLS_ERR_MALFORMED);
		copy = hs_hash;
		sha256_final(&copy, digest);
		tls_prf_sha256(master_secret, 48, "server finished", digest, 32,
			       expected, 12);
		if (memcmp(app_plain + 4, expected, 12) != 0) {
			log_tls("server Finished verify FAILED");
			return tls_fail(TLS_ERR_VERIFY);
		}
	}
	log_tls("server Finished verified");

	/* Application data: HTTP request. */
	{
		static char req[1024];
		uint32_t pos = 0;
		const char *src;
		src = "GET ";
		while (*src)
			req[pos++] = *src++;
		src = path;
		while (*src && pos < sizeof(req) - 1)
			req[pos++] = *src++;
		src = " HTTP/1.1\r\nHost: ";
		while (*src && pos < sizeof(req) - 1)
			req[pos++] = *src++;
		src = host;
		while (*src && pos < sizeof(req) - 1)
			req[pos++] = *src++;
		if (port != 443) {
			char digits[8];
			int nd = 0;
			uint32_t v = port;
			uint32_t k;
			if (pos < sizeof(req) - 1)
				req[pos++] = ':';
			while (v > 0 && nd < 7) {
				digits[nd++] = (char)('0' + (v % 10));
				v /= 10;
			}
			for (k = (uint32_t)nd; k > 0; k--) {
				if (pos < sizeof(req) - 1)
					req[pos++] = digits[k - 1];
			}
		}
		src = "\r\nUser-Agent: WinFromRust/0.3\r\n"
		      "Connection: close\r\nAccept: */*\r\n\r\n";
		while (*src && pos < sizeof(req) - 1)
			req[pos++] = *src++;
		send_record(23, (const uint8_t *)req, pos, 1);
	}

	/* Receive application data records until close_notify / FIN. */
	{
		uint32_t total = 0;
		for (;;) {
			uint8_t rtype;
			rc = recv_encrypted_record(&rtype, 300);
			if (rc == 1)
				break;	/* close_notify */
			if (rc < 0) {
				if (total > 0 && rc == TLS_ERR_TIMEOUT)
					break;
				return tls_fail(rc);
			}
			if (rtype == 23) {
				uint32_t take = last_plain_len;
				if (take > out_cap - total)
					take = out_cap - total;
				memcpy(out + total, app_plain, take);
				total += take;
				if (last_plain_len > take)
					break;	/* truncated at cap, fine */
			}
			/* rtype 22 (post-handshake messages): ignore */
		}
		*out_raw_len = total;
	}

	/* close_notify, then TCP FIN. */
	{
		uint8_t alert[2];
		alert[0] = 0;
		alert[1] = 0;
		send_record(21, alert, 2, 1);
	}
	net_tcp_close_graceful();
	log_tls("response complete");
	return 0;
}
