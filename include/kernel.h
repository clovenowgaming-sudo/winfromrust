#ifndef WINFROMRUST_KERNEL_H
#define WINFROMRUST_KERNEL_H

#include <stdint.h>
#include <stddef.h>

/* --- Port I/O (x86) ---------------------------------------------------- */
static inline void outb(uint16_t port, uint8_t value)
{
	__asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
	uint8_t value;
	__asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
	return value;
}

static inline void io_wait(void)
{
	outb(0x80, 0x00);
}

static inline void outl(uint16_t port, uint32_t value)
{
	__asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint32_t inl(uint16_t port)
{
	uint32_t value;
	__asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
	return value;
}

/* --- Serial (COM1 + QEMU debugcon port 0xE9) --------------------------- */
void serial_init(void);
void serial_write_char(char c);
void serial_write_string(const char *s);

/* --- VGA text mode (early boot / panic output, before Rust WM) --------- */
void vga_clear(void);
void vga_set_color(uint8_t attr);
void vga_write_char(char c);
void vga_write_string(const char *s);

/* --- freestanding string/memory helpers (kernel/string.c) -------------- */
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int value, size_t n);
int   memcmp(const void *a, const void *b, size_t n);
int   bcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int   strcmp(const char *a, const char *b);
int   strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *dst, const char *src);

/* --- Panic -------------------------------------------------------------- */
void kernel_panic(const char *msg) __attribute__((noreturn));

#endif /* WINFROMRUST_KERNEL_H */
