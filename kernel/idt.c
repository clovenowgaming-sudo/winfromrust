/* WinFromRust OS - Interrupt Descriptor Table + dispatch. */
#include <kernel.h>
#include <idt.h>
#include <pic.h>
#include <pit.h>
#include <keyboard.h>
#include <mouse.h>

struct idt_entry {
	uint16_t base_lo;
	uint16_t sel;
	uint8_t  zero;
	uint8_t  flags;
	uint16_t base_hi;
} __attribute__((packed));

struct idt_ptr {
	uint16_t limit;
	uint32_t base;
} __attribute__((packed));

static struct idt_entry idt_entries[256];
static struct idt_ptr idt_pointer;

#define ISR_DECL(n) extern void isr##n(void);
ISR_DECL(0)  ISR_DECL(1)  ISR_DECL(2)  ISR_DECL(3)
ISR_DECL(4)  ISR_DECL(5)  ISR_DECL(6)  ISR_DECL(7)
ISR_DECL(8)  ISR_DECL(9)  ISR_DECL(10) ISR_DECL(11)
ISR_DECL(12) ISR_DECL(13) ISR_DECL(14) ISR_DECL(15)
ISR_DECL(16) ISR_DECL(17) ISR_DECL(18) ISR_DECL(19)
ISR_DECL(20) ISR_DECL(21) ISR_DECL(22) ISR_DECL(23)
ISR_DECL(24) ISR_DECL(25) ISR_DECL(26) ISR_DECL(27)
ISR_DECL(28) ISR_DECL(29) ISR_DECL(30) ISR_DECL(31)
ISR_DECL(32) ISR_DECL(33) ISR_DECL(34) ISR_DECL(35)
ISR_DECL(36) ISR_DECL(37) ISR_DECL(38) ISR_DECL(39)
ISR_DECL(40) ISR_DECL(41) ISR_DECL(42) ISR_DECL(43)
ISR_DECL(44) ISR_DECL(45) ISR_DECL(46) ISR_DECL(47)

typedef void (*isr_fn)(void);
static isr_fn const isr_table[48] = {
	isr0, isr1, isr2, isr3, isr4, isr5, isr6, isr7,
	isr8, isr9, isr10, isr11, isr12, isr13, isr14, isr15,
	isr16, isr17, isr18, isr19, isr20, isr21, isr22, isr23,
	isr24, isr25, isr26, isr27, isr28, isr29, isr30, isr31,
	isr32, isr33, isr34, isr35, isr36, isr37, isr38, isr39,
	isr40, isr41, isr42, isr43, isr44, isr45, isr46, isr47
};

static void idt_set_gate(int num, void *handler)
{
	uint32_t base = (uint32_t)handler;
	idt_entries[num].base_lo = (uint16_t)(base & 0xFFFF);
	idt_entries[num].sel = 0x08;		/* kernel code segment */
	idt_entries[num].zero = 0;
	idt_entries[num].flags = 0x8E;		/* present, ring 0, 32-bit int gate */
	idt_entries[num].base_hi = (uint16_t)((base >> 16) & 0xFFFF);
}

void idt_init(void)
{
	int i;
	idt_pointer.limit = (uint16_t)(sizeof(idt_entries) - 1);
	idt_pointer.base = (uint32_t)&idt_entries[0];
	for (i = 0; i < 48; i++)
		idt_set_gate(i, (void *)isr_table[i]);
	__asm__ volatile ("lidt %0" : : "m"(idt_pointer));
}

static const char *const exception_names[32] = {
	"#DE Divide Error", "#DB Debug", "#NMI NMI", "#BP Breakpoint",
	"#OF Overflow", "#BR BOUND", "#UD Invalid Opcode", "#NM No FPU",
	"#DF Double Fault", "#CS Coprocessor Segment", "#TS Invalid TSS",
	"#NP Segment Not Present", "#SS Stack Segment", "#GP General Protection",
	"#PF Page Fault", "#MF x87 FPU Error", "#AC Alignment Check",
	"#MC Machine Check", "#XM SIMD FPU Error", "Reserved 19",
	"Reserved 20", "#CP Control Protection", "Reserved 22", "Reserved 23",
	"Reserved 24", "Reserved 25", "Reserved 26", "Reserved 27",
	"Reserved 28", "Reserved 29", "Reserved 30", "Reserved 31"
};

static void append_hex(char *buf, int *pos, uint32_t value)
{
	static const char hex[] = "0123456789ABCDEF";
	int shift;
	buf[(*pos)++] = '0';
	buf[(*pos)++] = 'x';
	for (shift = 28; shift >= 0; shift -= 4)
		buf[(*pos)++] = hex[(value >> shift) & 0xF];
	buf[*pos] = '\0';
}

static void append_str(char *buf, int *pos, const char *s)
{
	while (*s) {
		buf[(*pos)++] = *s;
		s++;
	}
	buf[*pos] = '\0';
}

void dispatch_handler(regs_t *regs)
{
	if (regs->int_no < 32) {
		char buf[96];
		int pos = 0;
		buf[0] = '\0';
		append_str(buf, &pos, exception_names[regs->int_no & 31]);
		append_str(buf, &pos, "  err=");
		append_hex(buf, &pos, regs->err_code);
		append_str(buf, &pos, "  eip=");
		append_hex(buf, &pos, regs->eip);
		kernel_panic(buf);
	} else if (regs->int_no < 48) {
		uint8_t irq = (uint8_t)(regs->int_no - 32);
		if (irq == 0)
			pit_irq();
		else if (irq == 1)
			keyboard_irq();
		else if (irq == 12)
			mouse_irq();
		pic_send_eoi(irq);
	}
}
