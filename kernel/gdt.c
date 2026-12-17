/* WinFromRust OS - Global Descriptor Table: flat 32-bit segments. */
#include <kernel.h>
#include <gdt.h>

struct gdt_entry {
	uint16_t limit_low;
	uint16_t base_low;
	uint8_t  base_middle;
	uint8_t  access;
	uint8_t  granularity;
	uint8_t  base_high;
} __attribute__((packed));

struct gdt_ptr {
	uint16_t limit;
	uint32_t base;
} __attribute__((packed));

static struct gdt_entry gdt_entries[3];
static struct gdt_ptr gdt_pointer;

static void gdt_set_entry(int i, uint32_t base, uint32_t limit,
			  uint8_t access, uint8_t gran)
{
	gdt_entries[i].base_low = (uint16_t)(base & 0xFFFF);
	gdt_entries[i].base_middle = (uint8_t)((base >> 16) & 0xFF);
	gdt_entries[i].base_high = (uint8_t)((base >> 24) & 0xFF);
	gdt_entries[i].limit_low = (uint16_t)(limit & 0xFFFF);
	gdt_entries[i].granularity = (uint8_t)((limit >> 16) & 0x0F) | gran;
	gdt_entries[i].access = access;
}

void gdt_init(void)
{
	gdt_pointer.limit = (uint16_t)(sizeof(gdt_entries) - 1);
	gdt_pointer.base = (uint32_t)&gdt_entries[0];

	gdt_set_entry(0, 0, 0, 0, 0);			/* null descriptor */
	gdt_set_entry(1, 0, 0xFFFFFFFF, 0x9A, 0xCF);	/* kernel code */
	gdt_set_entry(2, 0, 0xFFFFFFFF, 0x92, 0xCF);	/* kernel data */

	__asm__ volatile ("lgdt %0" : : "m"(gdt_pointer));
	__asm__ volatile (
		"mov $0x10, %%ax\n"
		"mov %%ax, %%ds\n"
		"mov %%ax, %%es\n"
		"mov %%ax, %%fs\n"
		"mov %%ax, %%gs\n"
		"mov %%ax, %%ss\n"
		"ljmp $0x08, $1f\n"
		"1:\n"
		:
		:
		: "memory");
}
