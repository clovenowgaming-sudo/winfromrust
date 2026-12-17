/* WinFromRust OS - COM1 serial driver (+ QEMU/Bochs debugcon on 0xE9) */
#include <kernel.h>

#define COM1_PORT 0x3F8

void serial_init(void)
{
	outb(COM1_PORT + 1, 0x00);	/* disable all interrupts */
	outb(COM1_PORT + 3, 0x80);	/* enable DLAB (divisor latch) */
	outb(COM1_PORT + 0, 0x01);	/* divisor low: 115200 baud */
	outb(COM1_PORT + 1, 0x00);	/* divisor high */
	outb(COM1_PORT + 3, 0x03);	/* 8 bits, no parity, 1 stop bit */
	outb(COM1_PORT + 2, 0xC7);	/* FIFO enable + clear */
	outb(COM1_PORT + 4, 0x0B);	/* DTR + RTS, out2 */
}

static int serial_is_transmit_empty(void)
{
	return (inb(COM1_PORT + 5) & 0x20) != 0;
}

void serial_write_char(char c)
{
	if (c == '\n')
		serial_write_char('\r');
	while (!serial_is_transmit_empty())
		;
	outb(COM1_PORT, (uint8_t)c);
	outb(0xE9, (uint8_t)c);		/* QEMU -debugcon / Bochs */
}

void serial_write_string(const char *s)
{
	while (*s) {
		serial_write_char(*s);
		s++;
	}
}
