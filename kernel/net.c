/* WinFromRust OS - minimal IPv4 stack + HTTP client.
 *
 * Ethernet/ARP/IPv4/ICMP echo/UDP(DNS)/TCP(client), written for the
 * QEMU user-networking defaults: guest 10.0.2.15/24, gateway
 * 10.0.2.2, DNS proxy 10.0.2.3 (same defaults in VirtualBox NAT).
 * Everything is polling with PIT-tick (100 Hz) deadlines; one TCP
 * connection at a time. Used by the Rust Browser/Downloader apps
 * through the net_http_get() FFI in include/net.h. */
#include <kernel.h>
#include <pit.h>
#include <e1000.h>
#include <net.h>
#include <tls.h>

/* ---- byte order helpers -------------------------------------------------- */
static uint16_t get16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)(v & 0xFF);
}

static uint32_t get32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
		((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)((v >> 16) & 0xFF);
	p[2] = (uint8_t)((v >> 8) & 0xFF);
	p[3] = (uint8_t)(v & 0xFF);
}

/* Small serial diagnostics for network failures (visible in
 * QEMU -serial stdio / CI log). */
static void log_u32(uint32_t v)
{
	char digits[10];
	int n = 0;
	if (v == 0) {
		serial_write_char('0');
		return;
	}
	while (v > 0 && n < 10) {
		digits[n++] = (char)('0' + (v % 10));
		v /= 10;
	}
	while (n > 0)
		serial_write_char(digits[--n]);
}

static void log_ip_bytes(const uint8_t ip[4])
{
	int i;
	for (i = 0; i < 4; i++) {
		if (i > 0)
			serial_write_char('.');
		log_u32(ip[i]);
	}
}

static int ip_eq(const uint8_t a[4], const uint8_t b[4])
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static int ip_in_subnet(const uint8_t ip[4])
{
	/* our /24: 10.0.2.x */
	return ip[0] == 10 && ip[1] == 0 && ip[2] == 2;
}

static uint32_t checksum_add(const uint8_t *buf, uint32_t len, uint32_t sum)
{
	uint32_t i = 0;
	while (i + 1 < len) {
		sum += (uint32_t)(((uint16_t)buf[i] << 8) | buf[i + 1]);
		i += 2;
	}
	if (i < len)
		sum += (uint32_t)((uint16_t)buf[i] << 8);
	return sum;
}

static uint16_t checksum_finish(uint32_t sum)
{
	while (sum >> 16)
		sum = (sum & 0xFFFF) + (sum >> 16);
	return (uint16_t)(~sum & 0xFFFF);
}

static int parse_ipv4(const char *s, uint32_t len, uint8_t ip_out[4])
{
	uint32_t i = 0;
	int part;
	for (part = 0; part < 4; part++) {
		uint32_t value = 0;
		uint32_t digits = 0;
		while (i < len && s[i] >= '0' && s[i] <= '9') {
			value = value * 10 + (uint32_t)(s[i] - '0');
			if (value > 255)
				return -1;
			i++;
			digits++;
		}
		if (digits == 0)
			return -1;
		ip_out[part] = (uint8_t)value;
		if (part < 3) {
			if (i >= len || s[i] != '.')
				return -1;
			i++;
		}
	}
	return i == len ? 0 : -1;
}

/* ---- global network state ------------------------------------------------ */
static uint8_t our_mac[6];
static uint8_t our_ip[4] = {10, 0, 2, 15};
static uint8_t gateway_ip[4] = {10, 0, 2, 2};
static uint8_t dns_ip[4] = {10, 0, 2, 3};
static uint32_t net_flags;
static uint16_t ip_id_counter = 0x1234;

struct arp_entry {
	uint8_t ip[4];
	uint8_t mac[6];
	int used;
};
static struct arp_entry arp_cache[16];

static uint8_t tx_frame[2048];
static uint8_t rx_frame[2048];

static int dns_ready;
static uint32_t dns_len;
static uint8_t dns_buf[512];
static uint16_t dns_local_port = 53535;
static uint16_t dns_query_id;

static int ping_seen;
static uint16_t ping_expect_id;
static uint16_t ping_expect_seq;

/* TCP connection state (one at a time) */
#define TCP_CLOSED 0
#define TCP_SYN_SENT 1
#define TCP_ESTABLISHED 2

static int tcp_active;
static int tcp_state;
static int tcp_error;
static int tcp_fin;
static uint8_t tcp_remote_ip[4];
static uint16_t tcp_remote_port;
static uint16_t tcp_local_port = 40000;
static uint32_t tcp_seq;
static uint32_t tcp_ack_seq;
static char *tcp_out;
static uint32_t tcp_out_cap;
static uint32_t tcp_recv_len;

static void arp_learn(const uint8_t ip[4], const uint8_t mac[6])
{
	int i;
	int empty = -1;
	for (i = 0; i < 16; i++) {
		if (arp_cache[i].used && ip_eq(arp_cache[i].ip, ip)) {
			memcpy(arp_cache[i].mac, mac, 6);
			return;
		}
		if (!arp_cache[i].used && empty < 0)
			empty = i;
	}
	if (empty < 0)
		empty = 0;
	memcpy(arp_cache[empty].ip, ip, 4);
	memcpy(arp_cache[empty].mac, mac, 6);
	arp_cache[empty].used = 1;
}

static int arp_lookup(const uint8_t ip[4], uint8_t mac_out[6])
{
	int i;
	for (i = 0; i < 16; i++) {
		if (arp_cache[i].used && ip_eq(arp_cache[i].ip, ip)) {
			memcpy(mac_out, arp_cache[i].mac, 6);
			return 0;
		}
	}
	return -1;
}

static int eth_send(const uint8_t dst_mac[6], uint16_t ethertype,
		    const uint8_t *payload, uint32_t len)
{
	uint32_t total = 14 + len;
	if (total > sizeof(tx_frame))
		return -1;
	memcpy(tx_frame, dst_mac, 6);
	memcpy(tx_frame + 6, our_mac, 6);
	put16(tx_frame + 12, ethertype);
	memcpy(tx_frame + 14, payload, len);
	return e1000_send(tx_frame, total);
}

static int net_poll_once(void);

static int arp_resolve(const uint8_t ip[4], uint8_t mac_out[6])
{
	static uint8_t payload[28];
	static const uint8_t broadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
	uint32_t waited;

	if (arp_lookup(ip, mac_out) == 0)
		return 0;

	memset(payload, 0, sizeof(payload));
	put16(payload + 0, 1);		/* hardware type: Ethernet */
	put16(payload + 2, 0x0800);	/* protocol type: IPv4 */
	payload[4] = 6;
	payload[5] = 4;
	put16(payload + 6, 1);		/* operation: request */
	memcpy(payload + 8, our_mac, 6);
	memcpy(payload + 14, our_ip, 4);
	memcpy(payload + 24, ip, 4);	/* target protocol address */
	if (eth_send(broadcast, 0x0806, payload, sizeof(payload)) < 0)
		return -1;

	/* Wait ~2 s (polling + tick waits so timeouts track PIT time). */
	for (waited = 0; waited < 200; waited++) {
		uint32_t start = pit_get_ticks();
		net_poll_once();
		if (arp_lookup(ip, mac_out) == 0)
			return 0;
		while (pit_get_ticks() == start)
			net_poll_once();
	}
	e1000_debug_rx();
	serial_write_string("[NET] ARP timeout for ");
	log_ip_bytes(ip);
	serial_write_string("\n");
	return arp_lookup(ip, mac_out);
}

static int ip_send(const uint8_t dst_ip[4], uint8_t proto,
		   const uint8_t *payload, uint32_t len)
{
	static uint8_t next_hop_mac[6];
	uint8_t *ip = tx_frame + 14;
	uint32_t total_len;

	if (len > 1460)
		return -1;
	if (ip_in_subnet(dst_ip)) {
		if (arp_resolve(dst_ip, next_hop_mac) < 0)
			return -1;
	} else {
		if (arp_resolve(gateway_ip, next_hop_mac) < 0)
			return -1;
	}

	memset(ip, 0, 20);
	ip[0] = 0x45;			/* version 4, IHL 5 */
	total_len = 20 + len;
	put16(ip + 2, (uint16_t)total_len);
	put16(ip + 4, ip_id_counter++);
	put16(ip + 6, 0x4000);		/* DF */
	ip[8] = 64;			/* TTL */
	ip[9] = proto;
	memcpy(ip + 12, our_ip, 4);
	memcpy(ip + 16, dst_ip, 4);
	put16(ip + 10, checksum_finish(checksum_add(ip, 20, 0)));
	memcpy(ip + 20, payload, len);
	return eth_send(next_hop_mac, 0x0800, ip, 20 + len);
}

/* ---- TCP sending ---------------------------------------------------------- */
static uint8_t tcp_seg[2048];

static void tcp_send_packet(uint8_t flags, const uint8_t *payload,
			    uint32_t len)
{
	uint8_t *seg = tcp_seg;
	uint8_t pseudo[12];
	uint32_t sum;

	memset(seg, 0, 20);
	put16(seg + 0, tcp_local_port);
	put16(seg + 2, tcp_remote_port);
	put32(seg + 4, tcp_seq);
	put32(seg + 8, tcp_ack_seq);
	seg[12] = 5 << 4;		/* data offset */
	seg[13] = flags;
	put16(seg + 14, 8192);		/* window */
	if (len > 0)
		memcpy(seg + 20, payload, len);

	memcpy(pseudo + 0, our_ip, 4);
	memcpy(pseudo + 4, tcp_remote_ip, 4);
	pseudo[8] = 0;
	pseudo[9] = 6;
	put16(pseudo + 10, (uint16_t)(20 + len));
	sum = checksum_add(pseudo, 12, 0);
	sum = checksum_add(seg, 20 + len, sum);
	put16(seg + 16, checksum_finish(sum));

	ip_send(tcp_remote_ip, 6, seg, 20 + len);

	tcp_seq += len;
	if (flags & 0x02)	/* SYN consumes one sequence number */
		tcp_seq += 1;
	if (flags & 0x01)	/* FIN consumes one sequence number */
		tcp_seq += 1;
}

/* ---- incoming packet handling -------------------------------------------- */
static void handle_arp(const uint8_t *frame, uint32_t len)
{
	static uint8_t payload[28];
	const uint8_t *p = frame + 14;
	uint16_t op;

	if (len < 14 + 28)
		return;
	op = get16(p + 6);
	arp_learn(p + 14, p + 8);
	if (op == 1 && ip_eq(p + 24, our_ip)) {
		memset(payload, 0, sizeof(payload));
		put16(payload + 0, 1);
		put16(payload + 2, 0x0800);
		payload[4] = 6;
		payload[5] = 4;
		put16(payload + 6, 2);	/* reply */
		memcpy(payload + 8, our_mac, 6);
		memcpy(payload + 14, our_ip, 4);
		memcpy(payload + 18, p + 8, 6);
		memcpy(payload + 24, p + 14, 4);
		eth_send(p + 8, 0x0806, payload, sizeof(payload));
	}
}

static void handle_icmp(const uint8_t *src_ip, const uint8_t *p,
			uint32_t len)
{
	static uint8_t reply[512];
	uint32_t copy_len = len < sizeof(reply) ? len : sizeof(reply);

	if (len < 8)
		return;
	if (p[0] == 8) {	/* echo request -> echo reply */
		memcpy(reply, p, copy_len);
		reply[0] = 0;
		reply[2] = 0;
		reply[3] = 0;
		put16(reply + 2, checksum_finish(checksum_add(reply, copy_len, 0)));
		ip_send(src_ip, 1, reply, copy_len);
	} else if (p[0] == 0) {	/* echo reply */
		if (get16(p + 4) == ping_expect_id &&
		    get16(p + 6) == ping_expect_seq)
			ping_seen = 1;
	}
}

static void handle_udp(const uint8_t *p, uint32_t len)
{
	uint16_t dst_port = get16(p + 2);
	uint32_t payload_len;

	if (len < 8)
		return;
	payload_len = (uint32_t)get16(p + 4);
	if (payload_len < 8)
		return;
	payload_len -= 8;
	if (payload_len > len - 8)
		payload_len = len - 8;
	if (dst_port == dns_local_port) {
		uint32_t copy_len = payload_len < sizeof(dns_buf)
			? payload_len : sizeof(dns_buf);
		memcpy(dns_buf, p + 8, copy_len);
		dns_len = copy_len;
		dns_ready = 1;
	}
}

static void handle_tcp(const uint8_t *src_ip, const uint8_t *p, uint32_t len)
{
	uint16_t src_port, dst_port;
	uint32_t seq;
	uint32_t hdr_len;
	uint8_t flags;
	uint32_t payload_len;

	if (!tcp_active || len < 20)
		return;
	src_port = get16(p + 0);
	dst_port = get16(p + 2);
	if (src_port != tcp_remote_port || dst_port != tcp_local_port)
		return;
	if (!ip_eq(src_ip, tcp_remote_ip))
		return;
	seq = get32(p + 4);
	hdr_len = (uint32_t)(p[12] >> 4) * 4;
	flags = p[13];
	if (hdr_len < 20 || hdr_len > len)
		return;
	payload_len = len - hdr_len;

	if (flags & 0x04) {	/* RST */
		tcp_error = 1;
		return;
	}

	if (tcp_state == TCP_SYN_SENT) {
		if ((flags & 0x12) == 0x12) {	/* SYN+ACK */
			tcp_ack_seq = seq + 1;
			tcp_state = TCP_ESTABLISHED;
			tcp_send_packet(0x10, (const uint8_t *)0, 0);
		}
		return;
	}

	if (tcp_state != TCP_ESTABLISHED)
		return;

	if (payload_len > 0) {
		const uint8_t *data = p + hdr_len;
		uint32_t skip = 0;
		if (seq < tcp_ack_seq) {
			uint32_t diff = tcp_ack_seq - seq;
			if (diff >= payload_len)
				skip = payload_len;
			else
				skip = diff;
		}
		if (skip < payload_len) {
			uint32_t avail = tcp_out_cap - tcp_recv_len;
			uint32_t take = payload_len - skip;
			if (take > avail)
				take = avail;
			memcpy(tcp_out + tcp_recv_len, data + skip, take);
			tcp_recv_len += take;
		}
		if (seq + payload_len > tcp_ack_seq)
			tcp_ack_seq = seq + payload_len;
	}
	if (flags & 0x01) {	/* FIN consumes a sequence number */
		tcp_ack_seq += 1;
		tcp_fin = 1;
	}
	if (payload_len > 0 || (flags & 0x01))
		tcp_send_packet(0x10, (const uint8_t *)0, 0);
}

static void handle_ip(const uint8_t *frame, uint32_t len)
{
	const uint8_t *ip = frame + 14;
	uint32_t ihl, total_len, payload_len;
	uint8_t proto;

	if (len < 14 + 20)
		return;
	ihl = (uint32_t)(ip[0] & 0x0F) * 4;
	if (ihl < 20)
		return;
	total_len = get16(ip + 2);
	if (total_len < ihl || 14 + total_len > len) {
		if (total_len < ihl)
			return;
		total_len = len - 14;
	}
	proto = ip[9];
	arp_learn(ip + 12, frame + 6);	/* sender IP -> sender MAC */
	payload_len = total_len - ihl;

	if (proto == 1)
		handle_icmp(ip + 12, ip + ihl, payload_len);
	else if (proto == 17)
		handle_udp(ip + ihl, payload_len);
	else if (proto == 6)
		handle_tcp(ip + 12, ip + ihl, payload_len);
}

static int net_poll_once(void)
{
	int len = e1000_recv(rx_frame, sizeof(rx_frame));
	uint16_t ethertype;

	if (len < 14)
		return 0;
	ethertype = get16(rx_frame + 12);
	if (ethertype == 0x0806)
		handle_arp(rx_frame, (uint32_t)len);
	else if (ethertype == 0x0800)
		handle_ip(rx_frame, (uint32_t)len);
	return 1;
}

/* Poll until `done` flag set by a handler or deadline (ticks) passes.
 * The caller checks its own conditions each iteration. */
static void wait_ticks(uint32_t ticks)
{
	uint32_t start = pit_get_ticks();
	while ((uint32_t)(pit_get_ticks() - start) < ticks)
		net_poll_once();
}

/* ---- DNS ------------------------------------------------------------------- */
static uint8_t dns_query[256];

static uint32_t dns_skip_name(const uint8_t *msg, uint32_t len, uint32_t pos)
{
	while (pos < len) {
		uint8_t count = msg[pos];
		if (count == 0)
			return pos + 1;
		if ((count & 0xC0) == 0xC0)
			return pos + 2 <= len ? pos + 2 : len;
		pos += 1 + count;
	}
	return len;
}

static int dns_parse_a(uint8_t ip_out[4])
{
	uint32_t qd, an, pos, i;

	if (dns_len < 12)
		return -1;
	qd = get16(dns_buf + 4);
	an = get16(dns_buf + 6);
	pos = 12;
	for (i = 0; i < qd; i++) {
		pos = dns_skip_name(dns_buf, dns_len, pos);
		pos += 4;
		if (pos > dns_len)
			return -1;
	}
	for (i = 0; i < an; i++) {
		uint16_t type, rdlen;
		pos = dns_skip_name(dns_buf, dns_len, pos);
		if (pos + 10 > dns_len)
			return -1;
		type = get16(dns_buf + pos);
		rdlen = get16(dns_buf + pos + 8);
		if (type == 1 && rdlen == 4 && pos + 14 <= dns_len) {
			memcpy(ip_out, dns_buf + pos + 10, 4);
			return 0;
		}
		pos += 10 + rdlen;
	}
	return -1;
}

static int dns_resolve(const char *host, uint32_t host_len, uint8_t ip_out[4])
{
	uint32_t qlen;
	uint32_t pos;
	uint32_t i;
	int attempt;

	/* Build the query once; resend it on retry. */
	qlen = 0;
	memset(dns_query, 0, sizeof(dns_query));
	dns_query_id = (uint16_t)(0x3000 + pit_get_ticks() + dns_local_port);
	put16(dns_query + 0, dns_query_id);
	put16(dns_query + 2, 0x0100);	/* RD */
	put16(dns_query + 4, 1);	/* QDCOUNT */
	pos = 12;
	i = 0;
	while (i < host_len) {
		uint32_t label_start = i;
		uint32_t label_len = 0;
		while (i < host_len && host[i] != '.') {
			i++;
			label_len++;
		}
		if (label_len == 0 || label_len > 63 || pos + 1 + label_len + 1 >= sizeof(dns_query))
			return -1;
		dns_query[pos++] = (uint8_t)label_len;
		memcpy(dns_query + pos, host + label_start, label_len);
		pos += label_len;
		if (i < host_len)	/* skip '.' */
			i++;
	}
	dns_query[pos++] = 0;
	put16(dns_query + pos, 1);	/* QTYPE A */
	put16(dns_query + pos + 2, 1);	/* QCLASS IN */
	pos += 4;
	qlen = pos;

	dns_local_port++;
	if (dns_local_port > 54535)
		dns_local_port = 53535;

	for (attempt = 0; attempt < 2; attempt++) {
		static uint8_t seg[64];
		uint16_t udp_len = (uint16_t)(8 + qlen);
		dns_ready = 0;
		memset(seg, 0, 8);	/* clear stale checksum field */
		put16(seg + 0, dns_local_port);
		put16(seg + 2, 53);
		put16(seg + 4, udp_len);
		memcpy(seg + 8, dns_query, qlen);
		{
			uint32_t sum = 0;
			uint16_t csum;
			sum = checksum_add(our_ip, 4, sum);
			sum = checksum_add(dns_ip, 4, sum);
			sum += 17;
			sum += udp_len;
			sum = checksum_add(seg, udp_len, sum);
			csum = checksum_finish(sum);
			put16(seg + 6, csum == 0 ? 0xFFFF : csum);
		}
		if (ip_send(dns_ip, 17, seg, udp_len) < 0) {
			serial_write_string("[NET] DNS send failed (ARP?)\n");
			return -1;
		}
		wait_ticks(200);	/* 2 s */
		if (dns_ready && dns_parse_a(ip_out) == 0) {
			net_flags |= 2;
			return 0;
		}
		if (dns_ready) {
			serial_write_string("[NET] DNS response unparsable len=");
			log_u32(dns_len);
			serial_write_string("\n");
		}
	}
	e1000_debug_rx();
	serial_write_string("[NET] DNS timeout for ");
	serial_write_string(host);
	serial_write_string("\n");
	return -1;
}

/* ---- TCP connect / close --------------------------------------------------- */
static int tcp_connect(const uint8_t ip[4], uint16_t port)
{
	uint32_t waited = 0;
	uint32_t last_send = 0;

	tcp_active = 1;
	tcp_state = TCP_SYN_SENT;
	tcp_error = 0;
	tcp_fin = 0;
	tcp_recv_len = 0;
	memcpy(tcp_remote_ip, ip, 4);
	tcp_remote_port = port;
	tcp_local_port++;
	if (tcp_local_port > 60000)
		tcp_local_port = 40000;
	tcp_seq = 0x1A2B0000u + pit_get_ticks() * 2654435761u +
		(uint32_t)tcp_local_port;
	tcp_ack_seq = 0;

	tcp_send_packet(0x02, (const uint8_t *)0, 0);	/* SYN */
	while (waited < 300) {		/* 3 s */
		uint32_t start = pit_get_ticks();
		net_poll_once();
		if (tcp_state == TCP_ESTABLISHED)
			return 0;
		if (tcp_error) {
			tcp_active = 0;
			return -105;
		}
		while (pit_get_ticks() == start)
			net_poll_once();
		waited++;
		last_send++;
		if (last_send >= 50) {
			last_send = 0;
			if (tcp_state == TCP_SYN_SENT)
				tcp_send_packet(0x02, (const uint8_t *)0, 0);
		}
	}
	tcp_active = 0;
	return -102;
}

static void tcp_close(void)
{
	uint32_t waited;
	if (!tcp_active)
		return;
	if (tcp_state == TCP_ESTABLISHED && !tcp_fin)
		tcp_send_packet(0x11, (const uint8_t *)0, 0);	/* FIN+ACK */
	for (waited = 0; waited < 50 && !tcp_fin; waited++) {
		uint32_t start = pit_get_ticks();
		net_poll_once();
		while (pit_get_ticks() == start && !tcp_fin)
			net_poll_once();
	}
	tcp_active = 0;
	tcp_state = TCP_CLOSED;
}

/* ---- raw TCP stream API (for kernel/tls.c) --------------------------------- */

int net_tcp_connect_ip(const uint8_t ip[4], uint16_t port,
		       char *recv_buf, uint32_t recv_cap)
{
	tcp_out = recv_buf;
	tcp_out_cap = recv_cap;
	return tcp_connect(ip, port);
}

void net_tcp_send_data(const uint8_t *data, uint32_t len)
{
	while (len > 0) {
		uint32_t chunk = len > 1460 ? 1460 : len;
		tcp_send_packet(0x18, data, chunk);	/* PSH+ACK */
		data += chunk;
		len -= chunk;
	}
}

char *net_tcp_recv_buffer(uint32_t *len_out)
{
	*len_out = tcp_recv_len;
	return tcp_out;
}

void net_tcp_consume(uint32_t n)
{
	if (n > tcp_recv_len)
		n = tcp_recv_len;
	memmove(tcp_out, tcp_out + n, tcp_recv_len - n);
	tcp_recv_len -= n;
}

int net_tcp_poll(void)
{
	return net_poll_once();
}

int net_tcp_finished(void)
{
	return tcp_fin || tcp_error;
}

int net_tcp_error_state(void)
{
	return tcp_error;
}

void net_tcp_close_graceful(void)
{
	tcp_close();
}

/* ---- HTTP ------------------------------------------------------------------ */
static char http_url[768];
static char http_host[128];
static char http_path[512];
static char http_request[1024];
static uint16_t http_port;

static int starts_with(const char *s, const char *prefix)
{
	while (*prefix) {
		if (*s != *prefix)
			return 0;
		s++;
		prefix++;
	}
	return 1;
}

static int ci_equal(char a, char b)
{
	if (a >= 'A' && a <= 'Z')
		a = (char)(a - 'A' + 'a');
	if (b >= 'A' && b <= 'Z')
		b = (char)(b - 'A' + 'a');
	return a == b;
}

static int ci_contains(const char *haystack, uint32_t hay_len,
		       const char *needle)
{
	uint32_t nlen = 0;
	uint32_t i, j;
	while (needle[nlen])
		nlen++;
	if (nlen == 0 || hay_len < nlen)
		return 0;
	for (i = 0; i + nlen <= hay_len; i++) {
		int match = 1;
		for (j = 0; j < nlen; j++) {
			if (!ci_equal(haystack[i + j], needle[j])) {
				match = 0;
				break;
			}
		}
		if (match)
			return 1;
	}
	return 0;
}

static int ci_starts_at(const char *s, uint32_t avail, const char *needle)
{
	uint32_t i = 0;
	while (needle[i]) {
		if (i >= avail || !ci_equal(s[i], needle[i]))
			return 0;
		i++;
	}
	return 1;
}

static uint32_t dechunk_body(char *buf, uint32_t len)
{
	uint32_t read_pos = 0;
	uint32_t write_pos = 0;

	while (read_pos < len) {
		uint32_t size = 0;
		uint32_t digits = 0;
		while (read_pos < len && buf[read_pos] != '\n') {
			char c = buf[read_pos];
			uint32_t d;
			if (c >= '0' && c <= '9')
				d = (uint32_t)(c - '0');
			else if (c >= 'a' && c <= 'f')
				d = (uint32_t)(c - 'a' + 10);
			else if (c >= 'A' && c <= 'F')
				d = (uint32_t)(c - 'A' + 10);
			else if (c == '\r' || c == ';')
				break;
			else
				return len;	/* not chunked after all */
			size = size * 16 + d;
			if (size > 1048576)
				return len;
			read_pos++;
			digits++;
		}
		if (digits == 0)
			return len;
		while (read_pos < len && buf[read_pos] != '\n')
			read_pos++;
		if (read_pos < len)
			read_pos++;	/* skip '\n' */
		if (size == 0)
			break;
		if (read_pos + size > len)
			size = len - read_pos;
		memmove(buf + write_pos, buf + read_pos, size);
		write_pos += size;
		read_pos += size;
		if (read_pos + 1 < len && buf[read_pos] == '\r' &&
		    buf[read_pos + 1] == '\n')
			read_pos += 2;
		else if (read_pos < len && buf[read_pos] == '\n')
			read_pos++;
	}
	return write_pos;
}

static int http_get_inner(const char *url, char *out, uint32_t out_cap,
			  uint32_t *out_len, int depth);

static int http_get_inner(const char *url, char *out, uint32_t out_cap,
			  uint32_t *out_len, int depth)
{
	const char *host_start;
	const char *p;
	uint32_t url_len = 0;
	uint32_t host_len;
	uint8_t remote_ip[4];
	uint32_t tls_raw_len = 0;
	int tls_done = 0;
	int is_https = 0;
	int status;

	if (depth > 3)
		return -106;

	while (url[url_len] && url_len < sizeof(http_url) - 1)
		url_len++;
	memcpy(http_url, url, url_len);
	http_url[url_len] = '\0';

	if (starts_with(http_url, "https://")) {
		is_https = 1;
		host_start = http_url + 8;
	} else if (starts_with(http_url, "http://")) {
		host_start = http_url + 7;
	} else {
		return -100;
	}

	/* Host is up to the first ':' or '/'. */
	p = host_start;
	while (*p && *p != ':' && *p != '/')
		p++;
	host_len = (uint32_t)(p - host_start);
	if (host_len == 0 || host_len >= sizeof(http_host))
		return -100;
	memcpy(http_host, host_start, host_len);
	http_host[host_len] = '\0';

	http_port = is_https ? 443 : 80;
	if (*p == ':') {
		uint32_t port = 0;
		p++;
		while (*p >= '0' && *p <= '9') {
			port = port * 10 + (uint32_t)(*p - '0');
			p++;
		}
		if (port == 0 || port > 65535)
			return -100;
		http_port = (uint16_t)port;
	}
	if (*p == '/') {
		uint32_t i = 0;
		while (p[i] && i < sizeof(http_path) - 1) {
			http_path[i] = p[i];
			i++;
		}
		http_path[i] = '\0';
		if (p[i])
			return -100;	/* path too long */
	} else {
		http_path[0] = '/';
		http_path[1] = '\0';
	}

	if (parse_ipv4(http_host, host_len, remote_ip) < 0) {
		if (dns_resolve(http_host, host_len, remote_ip) < 0)
			return -101;
	}

	if (is_https) {
		int trc = tls_fetch_raw(http_host, host_len, remote_ip,
					http_port, http_path, out, out_cap,
					&tls_raw_len);
		if (trc < 0)
			return trc;
		tls_done = 1;
	} else {
	tcp_out = out;
	tcp_out_cap = out_cap;
	status = tcp_connect(remote_ip, http_port);
	if (status < 0)
		return status;

	{
		uint32_t pos = 0;
		const char *parts[3];
		int k;
		parts[0] = "GET ";
		for (k = 0; k < 3; k++) {
			const char *src = k == 0 ? "GET " :
				(k == 1 ? http_path : " HTTP/1.1\r\nHost: ");
			while (*src && pos < sizeof(http_request) - 1)
				http_request[pos++] = *src++;
		}
		{
			const char *src = http_host;
			while (*src && pos < sizeof(http_request) - 1)
				http_request[pos++] = *src++;
		}
		if (http_port != 80) {
			char digits[8];
			int nd = 0;
			uint32_t v = http_port;
			uint32_t i2;
			while (pos < sizeof(http_request) - 1 && nd < 7) {
				http_request[pos++] = ':';
				break;
			}
			while (v > 0 && nd < 7) {
				digits[nd++] = (char)('0' + (v % 10));
				v /= 10;
			}
			for (i2 = (uint32_t)nd; i2 > 0; i2--) {
				if (pos < sizeof(http_request) - 1)
					http_request[pos++] = digits[i2 - 1];
			}
		}
		{
			const char *tail =
				"\r\nUser-Agent: WinFromRust/0.2\r\n"
				"Connection: close\r\nAccept: */*\r\n\r\n";
			while (*tail && pos < sizeof(http_request) - 1)
				http_request[pos++] = *tail++;
		}
		http_request[pos] = '\0';
		tcp_send_packet(0x18, (const uint8_t *)http_request, pos);
	}

	{
		uint32_t last_activity = pit_get_ticks();
		uint32_t prev_len = 0;
		while (!tcp_fin && !tcp_error) {
			net_poll_once();
			if (tcp_recv_len != prev_len) {
				prev_len = tcp_recv_len;
				last_activity = pit_get_ticks();
			}
			if ((uint32_t)(pit_get_ticks() - last_activity) > 300)
				break;	/* 3 s idle */
		}
	}
	if (tcp_error) {
		tcp_close();
		return -105;
	}
	} /* end plain-HTTP else */

	{
		uint32_t raw_len = tls_done ? tls_raw_len : tcp_recv_len;
		uint32_t header_end = 0;
		uint32_t body_start;
		uint32_t body_len;
		uint32_t i;
		int is_redirect = 0;
		static char location[512];

		tcp_close();

		for (i = 0; i + 3 < raw_len; i++) {
			if (out[i] == '\r' && out[i + 1] == '\n' &&
			    out[i + 2] == '\r' && out[i + 3] == '\n') {
				header_end = i;
				break;
			}
		}
		if (header_end == 0 && raw_len < 4)
			return -106;

		/* Status code after the first space. */
		status = 0;
		{
			uint32_t i2 = 0;
			while (i2 < header_end && out[i2] != ' ')
				i2++;
			i2++;
			while (i2 < header_end && out[i2] >= '0' && out[i2] <= '9') {
				status = status * 10 + (out[i2] - '0');
				i2++;
			}
		}
		if (status < 100 || status > 999)
			return -106;

		is_redirect = (status == 301 || status == 302 ||
			       status == 303 || status == 307 ||
			       status == 308);

		if (is_redirect && ci_contains(out, header_end, "Location:")) {
			static char next_url[768];
			uint32_t loc_len = 0;
			uint32_t i2;
			/* Find the Location value. */
			int found = 0;
			for (i2 = 0; i2 + 9 <= header_end && !found; i2++) {
				if (ci_starts_at(out + i2, header_end - i2,
						 "Location:")) {
					uint32_t j = i2 + 9;
					while (j < header_end &&
					       (out[j] == ' ' || out[j] == '\t'))
						j++;
					while (j < header_end &&
					       out[j] != '\r' && out[j] != '\n' &&
					       loc_len < sizeof(location) - 1) {
						location[loc_len++] = out[j];
						j++;
					}
					found = 1;
				}
			}
			location[loc_len] = '\0';
			if (!found || loc_len == 0)
				is_redirect = 0;
			else {
				uint32_t pos = 0;
				const char *src;
				if (starts_with(location, "http://") ||
				    starts_with(location, "https://")) {
					src = location;
					while (*src && pos < sizeof(next_url) - 1)
						next_url[pos++] = *src++;
				} else if (location[0] == '/') {
					src = is_https ? "https://" : "http://";
					while (*src && pos < sizeof(next_url) - 1)
						next_url[pos++] = *src++;
					src = http_host;
					while (*src && pos < sizeof(next_url) - 1)
						next_url[pos++] = *src++;
					if (http_port != 80) {
						char digits[8];
						int nd = 0;
						uint32_t v = http_port;
						uint32_t k;
						if (pos < sizeof(next_url) - 1)
							next_url[pos++] = ':';
						while (v > 0 && nd < 7) {
							digits[nd++] =
								(char)('0' + (v % 10));
							v /= 10;
						}
						for (k = (uint32_t)nd; k > 0; k--) {
							if (pos < sizeof(next_url) - 1)
								next_url[pos++] =
									digits[k - 1];
						}
					}
					src = location;
					while (*src && pos < sizeof(next_url) - 1)
						next_url[pos++] = *src++;
				} else {
					/* Relative to the current path directory. */
					uint32_t last_slash = 0;
					uint32_t i3;
					src = is_https ? "https://" : "http://";
					while (*src && pos < sizeof(next_url) - 1)
						next_url[pos++] = *src++;
					src = http_host;
					while (*src && pos < sizeof(next_url) - 1)
						next_url[pos++] = *src++;
					for (i3 = 0; http_path[i3]; i3++) {
						if (http_path[i3] == '/')
							last_slash = i3;
					}
					for (i3 = 0; i3 <= last_slash &&
					     pos < sizeof(next_url) - 1; i3++)
						next_url[pos++] = http_path[i3];
					src = location;
					while (*src && pos < sizeof(next_url) - 1)
						next_url[pos++] = *src++;
				}
				next_url[pos] = '\0';
				return http_get_inner(next_url, out, out_cap,
						      out_len, depth + 1);
			}
		}

		body_start = header_end == 0 ? 0 : header_end + 4;
		if (body_start > raw_len)
			body_start = raw_len;
		body_len = raw_len - body_start;
		/* Detect chunked encoding in the headers before shifting. */
		{
			int is_chunked = ci_contains(out, header_end,
						     "Transfer-Encoding:") &&
					 ci_contains(out, header_end, "chunked");
			memmove(out, out + body_start, body_len);
			if (is_chunked)
				body_len = dechunk_body(out, body_len);
		}
		*out_len = body_len;
		return status;
	}
}

int net_http_get(const char *url, uint32_t url_len,
		 char *out, uint32_t out_cap, uint32_t *out_len)
{
	static char url_copy[768];

	if (!(net_flags & 1))
		return -103;
	if (url_len == 0 || url_len >= sizeof(url_copy))
		return -100;
	memcpy(url_copy, url, url_len);
	url_copy[url_len] = '\0';
	*out_len = 0;
	return http_get_inner(url_copy, out, out_cap, out_len, 0);
}

int net_ping(const char *ip_str, uint32_t str_len, uint32_t *elapsed_ticks)
{
	static uint8_t pkt[32];
	static uint8_t target[4];
	uint32_t start;
	uint32_t waited;

	if (!(net_flags & 1))
		return -1;
	if (parse_ipv4(ip_str, str_len, target) < 0)
		return -1;
	ping_expect_id = (uint16_t)(0x5700 + pit_get_ticks());
	ping_expect_seq = (uint16_t)(pit_get_ticks() >> 3);
	memset(pkt, 0, sizeof(pkt));
	pkt[0] = 8;			/* echo request */
	put16(pkt + 4, ping_expect_id);
	put16(pkt + 6, ping_expect_seq);
	memcpy(pkt + 8, "WinFromRustPing!", 16);
	put16(pkt + 2, checksum_finish(checksum_add(pkt, sizeof(pkt), 0)));
	ping_seen = 0;
	start = pit_get_ticks();
	if (ip_send(target, 1, pkt, sizeof(pkt)) < 0)
		return -1;
	for (waited = 0; waited < 200 && !ping_seen; waited++) {
		uint32_t tick_start = pit_get_ticks();
		net_poll_once();
		while (pit_get_ticks() == tick_start && !ping_seen)
			net_poll_once();
	}
	if (!ping_seen)
		return -1;
	*elapsed_ticks = pit_get_ticks() - start;
	return 0;
}

void net_init(void)
{
	if (e1000_init() < 0) {
		net_flags = 0;
		return;
	}
	e1000_get_mac(our_mac);
	net_flags = 1;
}

uint32_t net_state(void)
{
	static uint8_t mac[6];
	uint32_t flags = net_flags;
	if ((flags & 1) && arp_lookup(gateway_ip, mac) == 0)
		flags |= 4;
	if (net_flags & 2)
		flags |= 2;
	/* bit1 in net_flags tracks "DNS resolved"; expose as bit1. */
	return flags;
}
