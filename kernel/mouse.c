/* WinFromRust OS - PS/2 mouse driver (auxiliary port, IRQ12).
 * Initialises the controller (enable aux port + IRQ12), enables
 * packet reporting (0xF4) and collects 3-byte packets in the IRQ
 * handler. Deltas are accumulated for the main loop to consume. */
#include <kernel.h>
#include <mouse.h>

#define PS2_DATA_PORT 0x60
#define PS2_CMD_PORT  0x64

static int mouse_cycle;			/* 0,1,2 = next packet byte */
static uint8_t mouse_flags;
static volatile int acc_dx;
static volatile int acc_dy;
static volatile int mouse_buttons;
static volatile int mouse_has_event;

static int ps2_wait_read(void)
{
	int i;
	for (i = 0; i < 100000; i++) {
		if (inb(PS2_CMD_PORT) & 0x01)
			return 1;
	}
	return 0;
}

static int ps2_wait_write(void)
{
	int i;
	for (i = 0; i < 100000; i++) {
		if (!(inb(PS2_CMD_PORT) & 0x02))
			return 1;
	}
	return 0;
}

static void ps2_write_cmd(uint8_t cmd)
{
	ps2_wait_write();
	outb(PS2_CMD_PORT, cmd);
}

static uint8_t ps2_read_data(void)
{
	ps2_wait_read();
	return inb(PS2_DATA_PORT);
}

/* Send a command byte to the mouse; returns 1 on ACK (0xFA). */
static int mouse_write_cmd(uint8_t cmd)
{
	int i;
	ps2_wait_write();
	outb(PS2_CMD_PORT, 0xD4);	/* write next byte to aux device */
	ps2_wait_write();
	outb(PS2_DATA_PORT, cmd);
	for (i = 0; i < 100000; i++) {
		if (inb(PS2_CMD_PORT) & 0x01) {
			uint8_t resp = inb(PS2_DATA_PORT);
			return resp == 0xFA;
		}
	}
	return 0;
}

int mouse_init(void)
{
	uint8_t config;
	int ok = 1;

	mouse_cycle = 0;
	acc_dx = 0;
	acc_dy = 0;
	mouse_buttons = 0;
	mouse_has_event = 0;

	ps2_write_cmd(0xA8);		/* enable auxiliary interface */

	ps2_write_cmd(0x20);		/* read controller config byte */
	config = ps2_read_data();
	config |= 0x02;			/* enable IRQ12 */
	config &= (uint8_t)~0x10;	/* enable aux clock */
	ps2_write_cmd(0x60);		/* write config byte back */
	ps2_wait_write();
	outb(PS2_DATA_PORT, config);

	if (!mouse_write_cmd(0xF6))	/* set defaults */
		ok = 0;
	if (!mouse_write_cmd(0xF4))	/* enable data reporting */
		ok = 0;
	return ok;
}

void mouse_irq(void)
{
	uint8_t byte = inb(PS2_DATA_PORT);

	if (mouse_cycle == 0) {
		/* First byte: bit3 is always 1. If not, we are out of
		 * sync (e.g. a stray keyboard byte) - stay in cycle 0. */
		if (!(byte & 0x08))
			return;
		mouse_flags = byte;
		mouse_cycle = 1;
		return;
	}
	if (mouse_cycle == 1) {
		int dx = (int)byte;
		if (mouse_flags & 0x10)	/* sign-extend X */
			dx -= 256;
		if (mouse_flags & 0x40)	/* X overflow: drop delta */
			dx = 0;
		acc_dx += dx;
		mouse_cycle = 2;
		return;
	}
	/* mouse_cycle == 2 */
	{
		int dy = (int)byte;
		if (mouse_flags & 0x20)	/* sign-extend Y */
			dy -= 256;
		if (mouse_flags & 0x80)	/* Y overflow: drop delta */
			dy = 0;
		acc_dy -= dy;		/* mouse +Y is up, screen +Y is down */
		mouse_buttons = mouse_flags & 0x07;
		mouse_has_event = 1;
		mouse_cycle = 0;
	}
}

int mouse_poll(int *dx, int *dy, int *buttons)
{
	if (!mouse_has_event)
		return 0;
	*dx = acc_dx;
	*dy = acc_dy;
	*buttons = mouse_buttons;
	acc_dx = 0;
	acc_dy = 0;
	mouse_has_event = 0;
	return 1;
}
