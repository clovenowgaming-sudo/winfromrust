#ifndef WINFROMRUST_IDT_H
#define WINFROMRUST_IDT_H

#include <stdint.h>

/* Register frame built by the ISR stubs in kernel/isr.S.
 * Field order matches the stack layout (lowest address first). */
typedef struct {
	uint32_t gs, fs, es, ds;
	uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
	uint32_t int_no, err_code;
	uint32_t eip, cs, eflags;
	uint32_t useresp, ss;
} regs_t;

void idt_init(void);

/* Called from isr.S common stub. */
void dispatch_handler(regs_t *regs);

#endif
