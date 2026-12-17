/* WinFromRust OS - Intel 82540EM ("e1000", QEMU default NIC) driver.
 * PCI enumeration via CF8/CFC config ports, MMIO BAR0, polling RX/TX
 * descriptor rings in DMA buffers. No interrupts: the kernel polls
 * from the network stack's wait loops (PIT ticks drive timeouts). */
#include <kernel.h>
#include <pit.h>
#include <e1000.h>

#define RX_RING_SIZE 32
#define TX_RING_SIZE 8
#define PKT_BUF_SIZE 2048

struct rx_desc {
	uint64_t addr;
	uint16_t length;
	uint16_t checksum;
	uint8_t status;
	uint8_t errors;
	uint16_t special;
} __attribute__((packed));

struct tx_desc {
	uint64_t addr;
	uint16_t length;
	uint8_t cso;
	uint8_t cmd;
	uint8_t status;
	uint8_t css;
	uint16_t special;
} __attribute__((packed));

static volatile uint32_t *e1000_mmio;
static uint8_t e1000_mac[6];
static int e1000_present;
static uint16_t rx_tail_idx;
static uint16_t tx_tail_idx;

static uint8_t rx_buffers[RX_RING_SIZE][PKT_BUF_SIZE]
	__attribute__((aligned(16)));
static uint8_t tx_buffers[TX_RING_SIZE][PKT_BUF_SIZE]
	__attribute__((aligned(16)));
static struct rx_desc rx_ring[RX_RING_SIZE]
	__attribute__((aligned(16)));
static struct tx_desc tx_ring[TX_RING_SIZE]
	__attribute__((aligned(16)));

/* Register offsets (82540EM datasheet) */
#define REG_CTRL	0x0000
#define REG_STATUS	0x0008
#define REG_IMC		0x00D8
#define REG_RCTL	0x0100
#define REG_TCTL	0x0400
#define REG_TIPG	0x0410
#define REG_RDBAL	0x2800
#define REG_RDBAH	0x2804
#define REG_RDLEN	0x2808
#define REG_RDH		0x2810
#define REG_RDT		0x2818
#define REG_TDBAL	0x3800
#define REG_TDBAH	0x3804
#define REG_TDLEN	0x3808
#define REG_TDH		0x3810
#define REG_TDT		0x3818
#define REG_MTA		0x5200
#define REG_RAL0	0x5400
#define REG_RAH0	0x5404

static void log_hex32(uint32_t v)
{
	static const char hex[] = "0123456789abcdef";
	int shift;
	serial_write_string("0x");
	for (shift = 28; shift >= 0; shift -= 4)
		serial_write_char(hex[(v >> shift) & 0xF]);
}

static void log_mac_bytes(const uint8_t mac[6])
{
	static const char hex[] = "0123456789abcdef";
	int i, nib;
	for (i = 0; i < 6; i++) {
		if (i > 0)
			serial_write_char(':');
		for (nib = 4; nib >= 0; nib -= 4)
			serial_write_char(hex[(mac[i] >> nib) & 0xF]);
	}
}

static uint32_t reg_read(uint32_t off)
{
	return e1000_mmio[off >> 2];
}

static void reg_write(uint32_t off, uint32_t value)
{
	e1000_mmio[off >> 2] = value;
}

static uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t reg)
{
	uint32_t addr = 0x80000000u
		| ((uint32_t)bus << 16)
		| ((uint32_t)dev << 11)
		| ((uint32_t)fn << 8)
		| (uint32_t)(reg & 0xFC);
	outl(0xCF8, addr);
	return inl(0xCFC);
}

static void pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t reg,
			uint32_t value)
{
	uint32_t addr = 0x80000000u
		| ((uint32_t)bus << 16)
		| ((uint32_t)dev << 11)
		| ((uint32_t)fn << 8)
		| (uint32_t)(reg & 0xFC);
	outl(0xCF8, addr);
	outl(0xCFC, value);
}

static int is_e1000(uint16_t vendor, uint16_t device)
{
	if (vendor != 0x8086)
		return 0;
	switch (device) {
	case 0x100E:	/* 82540EM (QEMU e1000) */
	case 0x100F:	/* 82545GM */
	case 0x1075:	/* 82547EI */
	case 0x1076:	/* 82546EB */
	case 0x1077:	/* 82541PI */
	case 0x1078:	/* 82541ER */
		return 1;
	default:
		return 0;
	}
}

/* Returns 1 and fills *mmio_out when an e1000 is found. */
static int pci_find_e1000(volatile uint32_t **mmio_out)
{
	uint16_t bus, dev, fn;
	for (bus = 0; bus < 256; bus++) {
		for (dev = 0; dev < 32; dev++) {
			for (fn = 0; fn < 8; fn++) {
				uint32_t id = pci_read32((uint8_t)bus,
							 (uint8_t)dev,
							 (uint8_t)fn, 0x00);
				uint16_t vendor = (uint16_t)(id & 0xFFFF);
				uint16_t device = (uint16_t)(id >> 16);
				uint32_t bar0;
				if (vendor == 0xFFFF)
					continue;
				if (!is_e1000(vendor, device))
					continue;
				bar0 = pci_read32((uint8_t)bus, (uint8_t)dev,
						  (uint8_t)fn, 0x10);
				if (bar0 & 0x1u)
					continue;	/* I/O BAR, unsupported */
				/* Enable Memory Space + Bus Mastering in the
				 * PCI command register: without Bus Master
				 * the device may not DMA descriptors/packets. */
				{
					uint32_t cmd = pci_read32((uint8_t)bus,
								  (uint8_t)dev,
								  (uint8_t)fn, 0x04);
					cmd |= 0x00000006u;	/* MEM | BM */
					pci_write32((uint8_t)bus, (uint8_t)dev,
						    (uint8_t)fn, 0x04, cmd);
				}
				*mmio_out = (volatile uint32_t *)
					(uintptr_t)(bar0 & 0xFFFFFFF0u);
				return 1;
			}
		}
	}
	return 0;
}

int e1000_init(void)
{
	uint32_t ctrl;
	uint32_t i;
	int spin;

	if (!pci_find_e1000(&e1000_mmio))
		return -1;

	/* Reset the NIC and wait until the reset bit clears. */
	ctrl = reg_read(REG_CTRL);
	reg_write(REG_CTRL, ctrl | (1u << 26));
	for (spin = 0; spin < 100000; spin++) {
		if (!(reg_read(REG_CTRL) & (1u << 26)))
			break;
	}

	reg_write(REG_IMC, 0xFFFFFFFFu);	/* mask all interrupts */

	/* Transmitter init. */
	for (i = 0; i < TX_RING_SIZE; i++) {
		struct tx_desc *d = &tx_ring[i];
		memset(d, 0, sizeof(*d));
		d->addr = (uint64_t)(uintptr_t)&tx_buffers[i][0];
		d->status = 1;	/* DD: mark descriptor usable */
	}
	reg_write(REG_TDBAL, (uint32_t)(uintptr_t)&tx_ring[0]);
	reg_write(REG_TDBAH, 0);
	reg_write(REG_TDLEN, TX_RING_SIZE * (uint32_t)sizeof(struct tx_desc));
	reg_write(REG_TDH, 0);
	reg_write(REG_TDT, 0);
	tx_tail_idx = 0;
	reg_write(REG_TIPG, 10u | (4u << 10) | (18u << 20));
	reg_write(REG_TCTL, (1u << 1) | (1u << 0));	/* EN | PSP */

	/* Receiver init. */
	for (i = 0; i < RX_RING_SIZE; i++) {
		struct rx_desc *d = &rx_ring[i];
		memset(d, 0, sizeof(*d));
		d->addr = (uint64_t)(uintptr_t)&rx_buffers[i][0];
		d->status = 0;
	}
	reg_write(REG_RDBAL, (uint32_t)(uintptr_t)&rx_ring[0]);
	reg_write(REG_RDBAH, 0);
	reg_write(REG_RDLEN, RX_RING_SIZE * (uint32_t)sizeof(struct rx_desc));
	reg_write(REG_RDH, 0);
	reg_write(REG_RDT, RX_RING_SIZE - 1);
	rx_tail_idx = 0;
	/* EN | BAM (broadcast accept) | SECRC (strip CRC). BSIZE=0: 2048. */
	reg_write(REG_RCTL, (1u << 1) | (1u << 15) | (1u << 26));

	/* Clear multicast table. */
	for (i = 0; i < 128; i++)
		reg_write(REG_MTA + i * 4, 0);

	/* MAC address from RAL0/RAH0 (loaded from EEPROM by hardware). */
	{
		uint32_t ral = reg_read(REG_RAL0);
		uint32_t rah = reg_read(REG_RAH0);
		e1000_mac[0] = (uint8_t)(ral & 0xFF);
		e1000_mac[1] = (uint8_t)((ral >> 8) & 0xFF);
		e1000_mac[2] = (uint8_t)((ral >> 16) & 0xFF);
		e1000_mac[3] = (uint8_t)((ral >> 24) & 0xFF);
		e1000_mac[4] = (uint8_t)(rah & 0xFF);
		e1000_mac[5] = (uint8_t)((rah >> 8) & 0xFF);
		if ((e1000_mac[0] | e1000_mac[1] | e1000_mac[2] |
		     e1000_mac[3] | e1000_mac[4] | e1000_mac[5]) == 0) {
			/* Fall back to a locally administered address. */
			e1000_mac[0] = 0x52; e1000_mac[1] = 0x54;
			e1000_mac[2] = 0x00; e1000_mac[3] = 0x12;
			e1000_mac[4] = 0x34; e1000_mac[5] = 0x56;
			reg_write(REG_RAL0,
				(uint32_t)e1000_mac[0]
				| ((uint32_t)e1000_mac[1] << 8)
				| ((uint32_t)e1000_mac[2] << 16)
				| ((uint32_t)e1000_mac[3] << 24));
			reg_write(REG_RAH0,
				(1u << 31)
				| (uint32_t)e1000_mac[4]
				| ((uint32_t)e1000_mac[5] << 8));
		}
	}

	/* Link up: SLU (set link up) + ASDE (auto-speed detection). */
	ctrl = reg_read(REG_CTRL);
	reg_write(REG_CTRL, ctrl | (1u << 6) | (1u << 5));

	e1000_present = 1;
	serial_write_string("[E1000] found BAR=");
	log_hex32((uint32_t)(uintptr_t)e1000_mmio);
	serial_write_string(" STATUS=");
	log_hex32(reg_read(REG_STATUS));
	serial_write_string(" MAC=");
	log_mac_bytes(e1000_mac);
	serial_write_string("\n");
	return 0;
}

static uint32_t tx_timeout_log_count;
static uint32_t tx_send_log_count;

int e1000_send(const uint8_t *frame, uint32_t len)
{
	volatile struct tx_desc *d;
	uint32_t idx;
	uint32_t spin = 0;

	if (!e1000_present || len > PKT_BUF_SIZE)
		return -1;
	idx = tx_tail_idx;
	if (tx_send_log_count < 8) {
		tx_send_log_count++;
		serial_write_string("[E1000] send idx=");
		log_hex32(idx);
		serial_write_string(" len=");
		log_hex32(len);
		serial_write_string(" buf=");
		log_hex32((uint32_t)(uintptr_t)&tx_buffers[idx][0]);
		serial_write_string(" ring=");
		log_hex32((uint32_t)(uintptr_t)&tx_ring[0]);
		serial_write_string("\n");
	}
	d = &tx_ring[idx];
	memcpy(&tx_buffers[idx][0], frame, len);
	memset((void *)d, 0, sizeof(*d));
	d->addr = (uint64_t)(uintptr_t)&tx_buffers[idx][0];
	d->length = (uint16_t)len;
	d->cmd = 0x01 | 0x02 | 0x08;	/* EOP | IFCS | RS */
	d->status = 0;
	__asm__ volatile ("" ::: "memory");
	reg_write(REG_TDT, (idx + 1) & (TX_RING_SIZE - 1));
	/* Wait for completion. A short spin is not enough: under
	 * emulation the device model may only process the descriptor
	 * at the next timer/API slice, so wait up to ~500 ms of PIT
	 * ticks (with a large spin cap as fallback if ticks stall).
	 * Completion is DD set *or* TDH advanced past this descriptor:
	 * the 82540/QEMU model advances TDH when it fetches the
	 * descriptor, and DD writeback can lag the async send. The
	 * upper layers poll RX for replies anyway, and this buffer is
	 * not reused until the ring wraps, so TDH is a safe signal. */
	{
		uint32_t start = pit_get_ticks();
		uint32_t want_tdh = (idx + 1) & (TX_RING_SIZE - 1);
		while (!(d->status & 0x01) && reg_read(REG_TDH) != want_tdh) {
			if ((uint32_t)(pit_get_ticks() - start) > 50)
				break;
			if (++spin > 5000000u)
				break;
		}
	}
	tx_tail_idx = (uint16_t)((idx + 1) & (TX_RING_SIZE - 1));
	if (!(d->status & 0x01) &&
	    reg_read(REG_TDH) != ((idx + 1) & (TX_RING_SIZE - 1))) {
		if (tx_timeout_log_count < 5) {
			tx_timeout_log_count++;
			serial_write_string("[E1000] TX timeout st=");
			log_hex32(d->status);
			serial_write_string(" TDH=");
			log_hex32(reg_read(REG_TDH));
			serial_write_string(" TDT=");
			log_hex32(reg_read(REG_TDT));
			serial_write_string(" STATUS=");
			log_hex32(reg_read(REG_STATUS));
			serial_write_string(" TDBAL=");
			log_hex32(reg_read(REG_TDBAL));
			serial_write_string(" TDLEN=");
			log_hex32(reg_read(REG_TDLEN));
			serial_write_string(" TCTL=");
			log_hex32(reg_read(REG_TCTL));
			serial_write_string(" CTRL=");
			log_hex32(reg_read(REG_CTRL));
			serial_write_string(" desc=");
			{
				static const char hexd[] = "0123456789abcdef";
				const uint8_t *raw =
					(const uint8_t *)(void *)&tx_ring[idx];
				uint32_t i;
				for (i = 0; i < 16; i++) {
					serial_write_char(hexd[(raw[i] >> 4) & 0xF]);
					serial_write_char(hexd[raw[i] & 0xF]);
				}
			}
			serial_write_string("\n");
		}
		return -1;
	}
	return 0;
}

int e1000_recv(uint8_t *out, uint32_t cap)
{
	volatile struct rx_desc *d;
	uint32_t len;
	uint32_t copy_len;

	if (!e1000_present)
		return -1;
	d = &rx_ring[rx_tail_idx];
	if (!(d->status & 0x01))
		return -1;	/* DD not set: nothing received */
	len = d->length;
	copy_len = len < cap ? len : cap;
	memcpy(out, (const void *)(uintptr_t)d->addr, copy_len);
	d->status = 0;
	__asm__ volatile ("" ::: "memory");
	reg_write(REG_RDT, rx_tail_idx);
	rx_tail_idx = (uint16_t)((rx_tail_idx + 1) & (RX_RING_SIZE - 1));
	return (int)len;
}

void e1000_debug_rx(void)
{
	static const char hexd[] = "0123456789abcdef";
	uint32_t d;

	if (!e1000_present)
		return;
	serial_write_string("[E1000RX] RCTL=");
	log_hex32(reg_read(REG_RCTL));
	serial_write_string(" RDH=");
	log_hex32(reg_read(REG_RDH));
	serial_write_string(" RDT=");
	log_hex32(reg_read(REG_RDT));
	serial_write_string(" RDLEN=");
	log_hex32(reg_read(REG_RDLEN));
	serial_write_string(" RDBAL=");
	log_hex32(reg_read(REG_RDBAL));
	serial_write_string("\n");
	for (d = 0; d < 2; d++) {
		const uint8_t *raw = (const uint8_t *)(void *)&rx_ring[d];
		uint32_t i;
		serial_write_string("[E1000RX] desc");
		log_hex32(d);
		serial_write_string("=");
		for (i = 0; i < 16; i++) {
			serial_write_char(hexd[(raw[i] >> 4) & 0xF]);
			serial_write_char(hexd[raw[i] & 0xF]);
		}
		serial_write_string("\n");
	}
}

void e1000_get_mac(uint8_t mac_out[6])
{
	int i;
	for (i = 0; i < 6; i++)
		mac_out[i] = e1000_mac[i];
}
