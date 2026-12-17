#ifndef WINFROMRUST_PIT_H
#define WINFROMRUST_PIT_H

#include <stdint.h>

void pit_init(uint32_t frequency_hz);	/* 100 Hz is used by kmain */
void pit_irq(void);			/* called from IDT IRQ0 handler */
uint32_t pit_get_ticks(void);

#endif
