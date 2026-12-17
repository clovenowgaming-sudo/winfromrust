/* WinFromRust OS - kernel panic: report on VGA + serial, then halt. */
#include <kernel.h>

void kernel_panic(const char *msg)
{
	int i;
	__asm__ volatile ("cli");
	vga_set_color(0x4F);	/* white on red */
	vga_clear();
	vga_write_string("\n  WinFromRust OS - KERNEL PANIC\n\n  ");
	vga_write_string(msg);
	vga_write_string("\n\n  System halted. Press reset / close QEMU.\n");

	serial_write_string("\n[PANIC] ");
	serial_write_string(msg);
	serial_write_string("\n");

	for (i = 0; i < 2000000; i++)
		__asm__ volatile ("nop");

	for (;;)
		__asm__ volatile ("hlt");
}
