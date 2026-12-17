#ifndef WINFROMRUST_NET_H
#define WINFROMRUST_NET_H

#include <stdint.h>

/* Minimal IPv4 stack for QEMU user networking (guest 10.0.2.15/24,
 * gateway/DNS alias 10.0.2.2 / DNS proxy 10.0.2.3). Implements
 * Ethernet + ARP + IPv4 + ICMP echo + UDP (DNS) + TCP client.
 *
 * net_http_get() follows up to 3 redirects and de-chunks the body.
 * Returns the HTTP status code (>=100) with the response *body* in
 * out/out_len, or a negative error:
 *   -100 invalid URL        -101 DNS failure     -102 TCP timeout
 *   -103 no NIC             -104 ARP timeout     -105 TCP reset/error
 *   -106 invalid HTTP       -109 unsupported scheme (https needs TLS)
 */
int net_http_get(const char *url, uint32_t url_len,
		 char *out, uint32_t out_cap, uint32_t *out_len);

/* ICMP echo to a dotted-quad IPv4 string. Returns elapsed PIT ticks
 * (10 ms units) on success, -1 on timeout/error. */
int net_ping(const char *ip_str, uint32_t str_len, uint32_t *elapsed_ticks);

void net_init(void);
uint32_t net_state(void);	/* bit0 NIC up, bit1 DNS resolved ok,
				   bit2 gateway ARP known */

#endif
