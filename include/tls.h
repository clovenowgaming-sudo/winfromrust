#ifndef WINFROMRUST_TLS_H
#define WINFROMRUST_TLS_H

#include <stdint.h>

/* TLS 1.2 client (kernel/tls.c): ECDHE-RSA-AES128-GCM-SHA256 with
 * X25519 key exchange, RSA certificate-chain verification against
 * the embedded Mozilla root store (kernel/roots.bin), hostname
 * verification, and AES-128-GCM records.
 *
 * tls_fetch_raw() performs the handshake, sends a plain HTTP/1.1
 * GET request for `path` on `host`, and writes the complete raw
 * HTTP response (headers + body) into out/out_cap. Returns 0 on
 * success or a negative TLS error:
 *   -120 handshake/TCP timeout or reset
 *   -121 certificate chain verification failed
 *   -122 hostname does not match certificate
 *   -123 unsupported cipher/curve/signature (incl. EC-signed chains)
 *   -124 peer sent a fatal alert (code logged to serial)
 *   -125 Finished/decrypt verification failed
 *   -126 malformed record or handshake message
 *   -127 buffer too small
 */
int tls_fetch_raw(const char *host, uint32_t host_len,
		  const uint8_t ip[4], uint16_t port, const char *path,
		  char *out, uint32_t out_cap, uint32_t *out_raw_len);

#endif
