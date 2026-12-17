#ifndef WINFROMRUST_X509_H
#define WINFROMRUST_X509_H

#include <stdint.h>

/* Minimal X.509 verification for TLS (kernel/x509.c):
 *  - DER parsing of the fields needed for chain building
 *  - RSA PKCS#1 v1.5 signature verification (SHA-256/384/512)
 *  - chain building up to the Mozilla root store (kernel/roots.bin)
 *  - hostname matching against SAN (dNSName) / CN fallback
 * EC-signed certificates currently return X509_ERR_UNSUPPORTED. */

#define X509_OK                 0
#define X509_ERR_PARSE          (-121)
#define X509_ERR_CHAIN          (-121)
#define X509_ERR_HOSTNAME       (-122)
#define X509_ERR_UNSUPPORTED    (-123)

#define TLS_CERT_MAX_COUNT 4
#define TLS_CERT_MAX_SIZE  4096

/* Verify a presented chain (leaf first) stored as fixed-size slots.
 * Returns X509_OK or a negative error code from above. */
int x509_verify_chain(const uint8_t *certs_storage,
		      const uint32_t *cert_lens, uint32_t cert_count,
		      const char *host, uint32_t host_len);

/* Verify a TLS ServerKeyExchange signature (rsa_pkcs1_sha256 only,
 * sigalg 0x0403) with the leaf certificate's RSA public key.
 * Returns 0 on success, negative on failure. */
int x509_verify_ske_signature(const uint8_t *leaf_der, uint32_t leaf_len,
			      uint16_t sigalg,
			      const uint8_t *sig, uint32_t sig_len,
			      const uint8_t *data, uint32_t data_len);

#endif
