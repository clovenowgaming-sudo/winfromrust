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
 *   -106 invalid HTTP       -109 unsupported scheme (not http/https)
 *   -120..-127 TLS errors (see tls.h)
 */
int net_http_get(const char *url, uint32_t url_len,
		 char *out, uint32_t out_cap, uint32_t *out_len);

/* ICMP echo to a dotted-quad IPv4 string. Returns elapsed PIT ticks
 * (10 ms units) on success, -1 on timeout/error. */
int net_ping(const char *ip_str, uint32_t str_len, uint32_t *elapsed_ticks);

void net_init(void);
uint32_t net_state(void);	/* bit0 NIC up, bit1 DNS resolved ok,
				   bit2 gateway ARP known */

/* Raw TCP stream API used by the TLS layer (kernel/tls.c). Incoming
 * bytes accumulate in the caller-provided buffer; consume bytes
 * from the front with net_tcp_consume(). */
int net_tcp_connect_ip(const uint8_t ip[4], uint16_t port,
		       char *recv_buf, uint32_t recv_cap);
void net_tcp_send_data(const uint8_t *data, uint32_t len);
char *net_tcp_recv_buffer(uint32_t *len_out);
void net_tcp_consume(uint32_t n);
int net_tcp_poll(void);		/* 1 if a packet was processed */
int net_tcp_finished(void);	/* FIN seen or RST error */
int net_tcp_error_state(void);
void net_tcp_close_graceful(void);

#endif
