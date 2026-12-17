/* WinFromRust OS - ISR stubs (GAS syntax).
 * 32 CPU exceptions + 16 hardware IRQs. Stubs push (dummy) err_code
 * and int_no, then share one common stub that saves all registers
 * and calls dispatch_handler(regs_t *). */

	.macro ISR num, has_err=0
	.globl isr\num
	.type isr\num, @function
isr\num:
	.if \has_err == 0
	push $0				/* dummy error code */
	.endif
	push $\num
	jmp isr_common_stub
	.endm

	.text

ISR 0
ISR 1
ISR 2
ISR 3
ISR 4
ISR 5
ISR 6
ISR 7
ISR 8, 1
ISR 9
ISR 10, 1
ISR 11, 1
ISR 12, 1
ISR 13, 1
ISR 14, 1
ISR 15
ISR 16
ISR 17, 1
ISR 18
ISR 19
ISR 20
ISR 21, 1
ISR 22
ISR 23
ISR 24
ISR 25
ISR 26
ISR 27
ISR 28
ISR 29
ISR 30
ISR 31
ISR 32
ISR 33
ISR 34
ISR 35
ISR 36
ISR 37
ISR 38
ISR 39
ISR 40
ISR 41
ISR 42
ISR 43
ISR 44
ISR 45
ISR 46
ISR 47

	.globl isr_common_stub
	.type isr_common_stub, @function
isr_common_stub:
	pusha				/* eax ecx edx ebx esp ebp esi edi */
	push %ds
	push %es
	push %fs
	push %gs
	mov $0x10, %ax
	mov %ax, %ds
	mov %ax, %es
	mov %ax, %fs
	mov %ax, %gs
	mov %esp, %eax
	push %eax			/* regs_t * argument */
	call dispatch_handler
	pop %eax
	pop %gs
	pop %fs
	pop %es
	pop %ds
	popa
	add $8, %esp			/* drop int_no + err_code */
	iret
	.size isr_common_stub, . - isr_common_stub
