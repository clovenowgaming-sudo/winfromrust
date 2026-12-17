/* WinFromRust OS - 8259 PIC: remap IRQ0..15 to vectors 32..47,
 * unmask only IRQ0 (timer) and IRQ1 (keyboard). */
#include <kernel.h>
#include <pic.h>

#define PIC1_COMMAND 0x20
#define PIC1_DATA    0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA    0xA1

void pic_remap(void)
{
	uint8_t mask1 = inb(PIC1_DATA);
	uint8_t mask2 = inb(PIC2_DATA);

	outb(PIC1_COMMAND, 0x11); io_wait();	/* ICW1: initialise */
	outb(PIC2_COMMAND, 0x11); io_wait();
	outb(PIC1_DATA, 0x20);    io_wait();	/* ICW2: master offset 32 */
	outb(PIC2_DATA, 0x28);    io_wait();	/* ICW2: slave offset 40 */
	outb(PIC1_DATA, 0x04);    io_wait();	/* ICW3: slave on IRQ2 */
	outb(PIC2_DATA, 0x02);    io_wait();
	outb(PIC1_DATA, 0x01);    io_wait();	/* ICW4: 8086 mode */
	outb(PIC2_DATA, 0x01);    io_wait();

	(void)mask1;
	(void)mask2;
	outb(PIC1_DATA, 0xF8);	/* timer + keyboard + cascade (slave) */
	outb(PIC2_DATA, 0xEF);	/* + IRQ12 (PS/2 mouse) */
}

void pic_send_eoi(uint8_t irq)
{
	if (irq >= 8)
		outb(PIC2_COMMAND, 0x20);
	outb(PIC1_COMMAND, 0x20);
}
