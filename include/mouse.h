#ifndef WINFROMRUST_MOUSE_H
#define WINFROMRUST_MOUSE_H

#include <stdint.h>

/* PS/2 mouse on the auxiliary PS/2 port (IRQ12, polling packets
 * queued by the IRQ handler). mouse_poll() returns accumulated
 * deltas since the last call; *buttons bit0=left, bit1=right,
 * bit2=middle. */
int mouse_init(void);	/* 1 = ACK ok, 0 = no response */
void mouse_irq(void);	/* called from IDT IRQ12 handler */
int mouse_poll(int *dx, int *dy, int *buttons);

#endif
