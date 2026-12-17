#ifndef WINFROMRUST_E1000_H
#define WINFROMRUST_E1000_H

#include <stdint.h>

/* Intel 82540EM (QEMU "e1000") NIC driver: PCI enumeration + MMIO
 * register access + DMA descriptor rings. Polling only (no IRQ). */
int e1000_init(void);				/* 0 = ok, -1 = no NIC */
int e1000_send(const uint8_t *frame, uint32_t len);
int e1000_recv(uint8_t *out, uint32_t cap);	/* frame len or -1 */
void e1000_get_mac(uint8_t mac_out[6]);
void e1000_debug_rx(void);	/* serial dump of RX regs/descriptors */

#endif
