/* WinFromRust OS - kernel entry point (called from boot/boot.S).
 * Initialises GDT/IDT/PIC/PIT/keyboard, hands the screen over to
 * the Rust window manager, then runs the input/tick event loop. */
#include <kernel.h>
#include <gdt.h>
#include <idt.h>
#include <pic.h>
#include <pit.h>
#include <keyboard.h>
#include <mouse.h>
#include <net.h>
#include <wm.h>

#define MULTIBOOT_MAGIC 0x2BADB002

static void log_line(const char *s)
{
	serial_write_string(s);
	serial_write_string("\n");
	vga_write_string(s);
	vga_write_string("\n");
}

/* Enable SSE (required by the i686 Rust ABI: SSE2 is mandatory there).
 * Sets CR0.EM=0/MP=1/TS=0 and CR4.OSFXSR+OSXMMEXCPT so SSE2 instructions
 * emitted by the Rust staticlib execute instead of raising #UD/#NM.
 * The C kernel itself is compiled -mno-sse and never touches XMM/MMX
 * state, and interrupts save no FP state (single-threaded kernel). */
static void sse_init(void)
{
	uint32_t cr0, cr4;
	__asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
	cr0 &= ~((1u << 2) | (1u << 3));	/* EM=0, TS=0 */
	cr0 |= (1u << 1);			/* MP=1 */
	__asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));
	__asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
	cr4 |= (1u << 9) | (1u << 10);		/* OSFXSR + OSXMMEXCPT */
	__asm__ volatile ("mov %0, %%cr4" : : "r"(cr4));
	__asm__ volatile ("fninit");
}

static void serial_write_u32(uint32_t value)
{
	char digits[10];
	int n = 0;
	if (value == 0) {
		serial_write_char('0');
		return;
	}
	while (value > 0 && n < 10) {
		digits[n++] = (char)('0' + (value % 10));
		value /= 10;
	}
	while (n > 0)
		serial_write_char(digits[--n]);
}

static void serial_write_i32(int32_t value)
{
	if (value < 0) {
		serial_write_char('-');
		/* negation via unsigned arithmetic handles INT32_MIN */
		serial_write_u32(0u - (uint32_t)value);
	} else {
		serial_write_u32((uint32_t)value);
	}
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

	if (mouse_init())
		log_line("[OK] PS/2 mouse ready (IRQ12, drag windows!)");
	else
		log_line("[WARN] PS/2 mouse did not ACK (keyboard-only mode)");

	sse_init();
	log_line("[OK] SSE enabled (CR4.OSFXSR) for the Rust staticlib");

	__asm__ volatile ("sti");

	log_line("[OK] Interrupts enabled");

	net_init();
	if (net_state() & 1)
		log_line("[OK] Network: e1000 NIC ready (10.0.2.15/24 QEMU user-net)");
	else
		log_line("[WARN] No e1000 NIC found (Browser/Downloader offline)");

	log_line("[OK] Starting Rust window manager...");
	wm_init();

	/* Printed only after Rust init returns: the CI smoke test
	 * greps the serial log for this marker. */
	serial_write_string("WINFROMRUST_BOOT_OK wm_init done\n");

	/* Optional live-network check: fetches http://example.com/ over
	 * the e1000 + TCP/IP stack and logs the result. The boot marker
	 * above is already emitted, so a network failure here never
	 * fails the boot smoke test; the [NETTEST] line in serial.log
	 * shows whether DNS+TCP+HTTP worked end to end. */
	if (net_state() & 1) {
		static char nettest_buf[2048];
		uint32_t nettest_len = 0;
		uint32_t ping_ticks = 0;
		int ping_rc = net_ping("10.0.2.2", 8, &ping_ticks);
		serial_write_string("[NETTEST] ping 10.0.2.2 rc=");
		serial_write_i32((int32_t)ping_rc);
		serial_write_string(" ticks=");
		serial_write_u32(ping_ticks);
		serial_write_string("\n");
		int code = net_http_get("http://example.com/", 19,
					nettest_buf, sizeof(nettest_buf),
					&nettest_len);
		serial_write_string("[NETTEST] http://example.com/ status=");
		serial_write_i32((int32_t)code);
		serial_write_string(" body_len=");
		serial_write_u32(nettest_len);
		serial_write_string("\n");
		if (ping_rc == 0) {
			uint32_t https_len = 0;
			int https_code =
				net_http_get("https://example.com/", 20,
					     nettest_buf, sizeof(nettest_buf),
					     &https_len);
			serial_write_string("[NETTEST] https://example.com/ status=");
			serial_write_i32((int32_t)https_code);
			serial_write_string(" body_len=");
			serial_write_u32(https_len);
			serial_write_string("\n");
		}
	}

	for (;;) {
		int key = keyboard_pop();
		int mdx, mdy, mbuttons;
		if (key != 0)
			wm_handle_key((int32_t)key);
		if (mouse_poll(&mdx, &mdy, &mbuttons))
			wm_mouse_move((int32_t)mdx, (int32_t)mdy, (int32_t)mbuttons);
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
