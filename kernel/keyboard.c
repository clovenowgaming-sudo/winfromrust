/* WinFromRust OS - PS/2 keyboard driver (scancode set 1).
 * IRQ1 handler reads scancodes, converts them to ASCII / special
 * key codes and pushes them into a ring buffer for kmain. */
#include <kernel.h>
#include <keyboard.h>

#define KEY_QUEUE_SIZE 128	/* power of two: index with & 127 */

static volatile int key_queue[KEY_QUEUE_SIZE];
static volatile uint8_t queue_head;	/* consumer (kmain) */
static volatile uint8_t queue_tail;	/* producer (IRQ) */
static uint8_t shift_down;
static uint8_t extended;		/* last byte was 0xE0 prefix */

/* Scancode map, index = scancode & 0x7F. 0 = unmapped. */
static const char scancode_map[128] = {
	0, 27, '1','2','3','4','5','6','7','8','9','0','-','=', '\b','\t',
	'q','w','e','r','t','y','u','i','o','p','[',']','\n', 0,
	'a','s','d','f','g','h','j','k','l',';','\'','`', 0,'\\',
	'z','x','c','v','b','n','m',',','.','/', 0,'*', 0,' ',
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

static const char scancode_shift_map[128] = {
	0, 27, '!','@','#','$','%','^','&','*','(',')','_','+', '\b','\t',
	'Q','W','E','R','T','Y','U','I','O','P','{','}','\n', 0,
	'A','S','D','F','G','H','J','K','L',':','"','~', 0,'|',
	'Z','X','C','V','B','N','M','<','>','?', 0,'*', 0,' ',
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};

static void queue_push(int key)
{
	uint8_t next = (uint8_t)((queue_tail + 1) & (KEY_QUEUE_SIZE - 1));
	if (next == queue_head)
		return;		/* queue full: drop key */
	key_queue[queue_tail] = key;
	queue_tail = next;
}

void keyboard_init(void)
{
	queue_head = 0;
	queue_tail = 0;
	shift_down = 0;
	extended = 0;
	while (inb(0x64) & 0x01)	/* drain stale bytes */
		(void)inb(0x60);
}

void keyboard_irq(void)
{
	uint8_t scancode = inb(0x60);

	if (scancode == 0xE0) {		/* extended-key prefix */
		extended = 1;
		return;
	}
	if (scancode & 0x80) {		/* break (key release) */
		uint8_t make = (uint8_t)(scancode & 0x7F);
		if (make == 0x2A || make == 0x36)
			shift_down = 0;
		extended = 0;
		return;
	}

	/* key make (press) */
	if (scancode == 0x2A || scancode == 0x36) {	/* L/R shift */
		shift_down = 1;
		return;
	}

	if (extended) {
		extended = 0;
		switch (scancode) {
		case 0x48: queue_push(KEY_UP);     return;
		case 0x50: queue_push(KEY_DOWN);   return;
		case 0x4B: queue_push(KEY_LEFT);   return;
		case 0x4D: queue_push(KEY_RIGHT);  return;
		case 0x49: queue_push(KEY_PGUP);   return;
		case 0x51: queue_push(KEY_PGDN);   return;
		case 0x53: queue_push(KEY_DELETE); return;
		default:   return;
		}
	}

	/* Plain (non-extended) arrow keys sent by some controllers. */
	switch (scancode) {
	case 0x48: queue_push(KEY_UP);    return;
	case 0x50: queue_push(KEY_DOWN);  return;
	case 0x4B: queue_push(KEY_LEFT);  return;
	case 0x4D: queue_push(KEY_RIGHT); return;
	case 0x3B: queue_push(KEY_F1); return;
	case 0x3C: queue_push(KEY_F2); return;
	case 0x3D: queue_push(KEY_F3); return;
	case 0x3E: queue_push(KEY_F4); return;
	case 0x3F: queue_push(KEY_F5); return;
	case 0x40: queue_push(KEY_F6); return;
	case 0x41: queue_push(KEY_F7); return;
	case 0x42: queue_push(KEY_F8); return;
	default: break;
	}

	{
		char c = shift_down ? scancode_shift_map[scancode]
				    : scancode_map[scancode];
		if (c != 0)
			queue_push((int)c);
	}
}

int keyboard_pop(void)
{
	int key;
	if (queue_head == queue_tail)
		return 0;
	key = key_queue[queue_head];
	queue_head = (uint8_t)((queue_head + 1) & (KEY_QUEUE_SIZE - 1));
	return key;
}
