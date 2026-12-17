#ifndef WINFROMRUST_KEYBOARD_H
#define WINFROMRUST_KEYBOARD_H

#include <stdint.h>

/* Key protocol shared between the C keyboard driver and the Rust WM:
 *   0          : no key
 *   > 0        : ASCII code (printable, '\n', '\b', '\t', 27 = ESC)
 *   KEY_UP/DOWN/LEFT/RIGHT, KEY_F1..KEY_F6 : special keys (negative) */
#define KEY_UP		(-1)
#define KEY_DOWN	(-2)
#define KEY_LEFT	(-3)
#define KEY_RIGHT	(-4)
#define KEY_F1		(-9)	/* toggle Start menu */
#define KEY_F2		(-10)	/* close focused window */
#define KEY_F3		(-11)	/* new window */
#define KEY_F4		(-12)	/* cycle focused window app */
#define KEY_F5		(-13)	/* shrink focused window */
#define KEY_F6		(-14)	/* grow focused window */

void keyboard_init(void);
void keyboard_irq(void);	/* called from IDT IRQ1 handler */
int  keyboard_pop(void);	/* -1.. or ASCII, 0 when queue empty */

#endif
