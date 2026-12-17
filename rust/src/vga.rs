//! VGA text-mode primitives (80x25 at 0xB8000).
//! Each cell is a u16: low byte = character (CP437), high byte = attribute.

pub const COLS: usize = 80;
pub const ROWS: usize = 25;
const VGA_TEXT: usize = 0xB8000;

pub const ATTR_DESKTOP: u8 = 0x1F; // white on blue
pub const ATTR_WINDOW_BODY: u8 = 0x70; // black on light grey
pub const ATTR_TITLE_FOCUSED: u8 = 0x1F; // white on blue
pub const ATTR_TITLE_UNFOCUSED: u8 = 0x78; // grey on light grey
pub const ATTR_TASKBAR: u8 = 0x70; // black on light grey
pub const ATTR_START_BUTTON: u8 = 0x2F; // white on green
pub const ATTR_BUTTON_PRESSED: u8 = 0x0F; // white on black
pub const ATTR_MENU_SELECTED: u8 = 0x1F; // white on blue

pub fn clear(attr: u8) {
    let blank: u16 = ((attr as u16) << 8) | (' ' as u16);
    let mut i: usize = 0;
    while i < COLS * ROWS {
        unsafe {
            let ptr = (VGA_TEXT + i * 2) as *mut u16;
            ptr.write_volatile(blank);
        }
        i += 1;
    }
}

pub fn put_char(x: usize, y: usize, ch: u8, attr: u8) {
    if x >= COLS || y >= ROWS {
        return;
    }
    let offset = (y * COLS + x) * 2;
    let cell: u16 = ((attr as u16) << 8) | (ch as u16);
    unsafe {
        let ptr = (VGA_TEXT + offset) as *mut u16;
        ptr.write_volatile(cell);
    }
}

/// Draw bytes starting at (x, y); stops at the right screen edge.
pub fn text(x: usize, y: usize, s: &[u8], attr: u8) {
    let mut cx = x;
    let mut i: usize = 0;
    while i < s.len() {
        if cx >= COLS {
            break;
        }
        put_char(cx, y, s[i], attr);
        cx += 1;
        i += 1;
    }
}

/// Draw bytes but never past `max_x` (exclusive) - used for window titles.
pub fn text_clipped(x: usize, y: usize, max_x: usize, s: &[u8], attr: u8) {
    let mut cx = x;
    let mut i: usize = 0;
    while i < s.len() {
        if cx >= max_x || cx >= COLS {
            break;
        }
        put_char(cx, y, s[i], attr);
        cx += 1;
        i += 1;
    }
}

pub fn fill_rect(x: usize, y: usize, w: usize, h: usize, ch: u8, attr: u8) {
    let mut dy: usize = 0;
    while dy < h {
        let mut dx: usize = 0;
        while dx < w {
            put_char(x + dx, y + dy, ch, attr);
            dx += 1;
        }
        dy += 1;
    }
}

/// Filled box with a title bar (row y+1) and 1-cell CP437 border:
/// 0xDA 0xC4 0xBF / 0xB3 ... 0xC0 0xC4 0xD9
pub fn draw_box(
    x: usize,
    y: usize,
    w: usize,
    h: usize,
    body_attr: u8,
    title_attr: u8,
    label: &[u8],
) {
    if w < 4 || h < 4 {
        return;
    }
    fill_rect(x, y, w, h, b' ', body_attr);

    let mut i: usize = 0;
    while i < w {
        put_char(x + i, y, 0xC4, body_attr);
        put_char(x + i, y + h - 1, 0xC4, body_attr);
        i += 1;
    }
    let mut j: usize = 0;
    while j < h {
        put_char(x, y + j, 0xB3, body_attr);
        put_char(x + w - 1, y + j, 0xB3, body_attr);
        j += 1;
    }
    put_char(x, y, 0xDA, body_attr);
    put_char(x + w - 1, y, 0xBF, body_attr);
    put_char(x, y + h - 1, 0xC0, body_attr);
    put_char(x + w - 1, y + h - 1, 0xD9, body_attr);

    // Title bar.
    fill_rect(x + 1, y + 1, w - 2, 1, b' ', title_attr);
    text_clipped(x + 2, y + 1, x + w - 1, label, title_attr);
}
