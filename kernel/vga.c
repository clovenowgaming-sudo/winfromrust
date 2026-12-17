/* WinFromRust OS - VGA text-mode driver (early boot output only;
 * the Rust window manager owns the screen after wm_init()). */
#include <kernel.h>

#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define VGA_BUFFER ((volatile uint16_t *)0xB8000)

static uint8_t vga_color = 0x07;	/* light grey on black */
static int vga_row;
static int vga_col;

void vga_set_color(uint8_t attr)
{
	vga_color = attr;
}

void vga_clear(void)
{
	uint16_t blank = (uint16_t)((vga_color << 8) | ' ');
	int i;
	for (i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
		VGA_BUFFER[i] = blank;
	vga_row = 0;
	vga_col = 0;
}

static void vga_scroll(void)
{
	int x, y;
	for (y = 0; y < VGA_HEIGHT - 1; y++) {
		for (x = 0; x < VGA_WIDTH; x++)
			VGA_BUFFER[y * VGA_WIDTH + x] =
				VGA_BUFFER[(y + 1) * VGA_WIDTH + x];
	}
	for (x = 0; x < VGA_WIDTH; x++)
		VGA_BUFFER[(VGA_HEIGHT - 1) * VGA_WIDTH + x] =
			(uint16_t)((vga_color << 8) | ' ');
	vga_row = VGA_HEIGHT - 1;
}

void vga_write_char(char c)
{
	if (c == '\n') {
		vga_col = 0;
		vga_row++;
	} else if (c == '\r') {
		vga_col = 0;
	} else if (c == '\b') {
		if (vga_col > 0)
			vga_col--;
	} else if (c >= ' ' && c <= '~') {
		VGA_BUFFER[vga_row * VGA_WIDTH + vga_col] =
			(uint16_t)((vga_color << 8) | (uint8_t)c);
		vga_col++;
		if (vga_col >= VGA_WIDTH) {
			vga_col = 0;
			vga_row++;
		}
	}
	if (vga_row >= VGA_HEIGHT)
		vga_scroll();
}

void vga_write_string(const char *s)
{
	while (*s) {
		vga_write_char(*s);
		s++;
	}
}
