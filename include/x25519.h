#ifndef WINFROMRUST_X25519_H
#define WINFROMRUST_X25519_H

#include <stdint.h>

/* X25519 (RFC 7748) over GF(2^255-19), implemented with the generic
 * bigint field operations in kernel/bigint.c. */
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t u[32]);
void x25519_base(uint8_t out[32], const uint8_t scalar[32]);

#endif
