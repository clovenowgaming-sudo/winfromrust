/* WinFromRust OS - PIT channel 0 timer.
 * NOTE: divisor is hardcoded for 100 Hz (1193182 / 100 = 11932)
 * so the freestanding kernel needs no division helper (__udivsi3). */
#include <kernel.h>
#include <pit.h>

static volatile uint32_t pit_ticks;

void pit_init(uint32_t frequency_hz)
{
	uint32_t divisor = 11932;	/* ~100 Hz */
	(void)frequency_hz;
	outb(0x43, 0x36);		/* channel 0, lobyte/hibyte, square wave */
	outb(0x40, (uint8_t)(divisor & 0xFF));
	outb(0x40, (uint8_t)((divisor >> 8) & 0xFF));
	pit_ticks = 0;
}

void pit_irq(void)
{
	pit_ticks++;
}

uint32_t pit_get_ticks(void)
{
	return pit_ticks;
}
