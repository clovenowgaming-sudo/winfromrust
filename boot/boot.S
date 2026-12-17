	/* WinFromRust OS - Multiboot entry (GAS syntax, i386) */
	.set MB_MAGIC,	0x1BADB002		/* Multiboot magic number */
	.set MB_FLAGS,	0x00000003		/* align modules + request mem info */
	.set MB_CHECKSUM, -(MB_MAGIC + MB_FLAGS)

	.section .multiboot
	.align 4
	.globl mboot_header
mboot_header:
	.long MB_MAGIC
	.long MB_FLAGS
	.long MB_CHECKSUM

	.section .bss
	.align 16
stack_bottom:
	.skip 16384				/* 16 KiB kernel stack */
	.globl stack_top
stack_top:

	.section .text
	.globl _start
	.type _start, @function
_start:
	mov $stack_top, %esp
	xor %ebp, %ebp
	and $-16, %esp
	push %ebx				/* Multiboot info pointer (2nd arg) */
	push %eax				/* Multiboot magic (1st arg) */
	call kmain
	cli
1:	hlt
	jmp 1b
	.size _start, . - _start
