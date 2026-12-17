/* WinFromRust OS - kernel entry point (called from boot/boot.S).
 * Initialises GDT/IDT/PIC/PIT/keyboard, hands the screen over to
 * the Rust window manager, then runs the input/tick event loop. */
#include <kernel.h>
#include <gdt.h>
#include <idt.h>
#include <pic.h>
#include <pit.h>
#include <keyboard.h>
#include <wm.h>

#define MULTIBOOT_MAGIC 0x2BADB002

static void log_line(const char *s)
{
	serial_write_string(s);
	serial_write_string("\n");
	vga_write_string(s);
	vga_write_string("\n");
}

void kmain(uint32_t magic, uint32_t mboot_info)
{
	(void)mboot_info;
	serial_init();
	vga_clear();
	vga_set_color(0x07);

	log_line("WinFromRust OS booting (C + Assembly kernel)...");
	if (magic == MULTIBOOT_MAGIC)
		log_line("[OK] GRUB Multiboot header accepted");
	else
		log_line("[WARN] unexpected multiboot magic, continuing");

	gdt_init();
	log_line("[OK] GDT loaded (flat segments)");

	idt_init();
	log_line("[OK] IDT loaded (32 exceptions + 16 IRQs)");

	pic_remap();
	log_line("[OK] PIC remapped to vectors 32..47");

	pit_init(100);
	log_line("[OK] PIT timer running at 100 Hz");

	keyboard_init();
	log_line("[OK] PS/2 keyboard ready");

	__asm__ volatile ("sti");

	log_line("[OK] Interrupts enabled, starting Rust window manager...");
	wm_init();

	/* Printed only after Rust init returns: the CI smoke test
	 * greps the serial log for this marker. */
	serial_write_string("WINFROMRUST_BOOT_OK wm_init done\n");

	for (;;) {
		int key = keyboard_pop();
		if (key != 0)
			wm_handle_key((int32_t)key);
		wm_tick(pit_get_ticks());
		if (wm_state() == 1)
			break;
		__asm__ volatile ("hlt");
	}

	serial_write_string("WINFROMRUST_SHUTDOWN requested\n");
	__asm__ volatile ("cli");
	for (;;)
		__asm__ volatile ("hlt");
}
