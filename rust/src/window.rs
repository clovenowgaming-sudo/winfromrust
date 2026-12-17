//! A single desktop window owned by the Rust window manager.

use crate::vga;

pub const KIND_NOTEPAD: u8 = 0;
pub const KIND_TERMINAL: u8 = 1;
pub const KIND_EXPLORER: u8 = 2;
pub const KIND_ABOUT: u8 = 3;

const MAX_TEXT: usize = 1024;

#[derive(Clone, Copy)]
pub struct Window {
    pub x: usize,
    pub y: usize,
    pub w: usize,
    pub h: usize,
    pub kind: u8,
    pub title: [u8; 28],
    pub title_len: usize,
    pub text: [u8; MAX_TEXT],
    pub text_len: usize,
}

pub const EMPTY_WINDOW: Window = Window {
    x: 0,
    y: 0,
    w: 0,
    h: 0,
    kind: KIND_NOTEPAD,
    title: [0; 28],
    title_len: 0,
    text: [0; MAX_TEXT],
    text_len: 0,
};

fn title_for(kind: u8) -> &'static [u8] {
    match kind {
        KIND_TERMINAL => b"WinFromRust Terminal",
        KIND_EXPLORER => b"File Explorer - C:\\WINFROMRUST",
        KIND_ABOUT => b"About WinFromRust",
        _ => b"Notepad - Untitled",
    }
}

impl Window {
    pub fn new(kind: u8, x: usize, y: usize, w: usize, h: usize) -> Window {
        let mut win = EMPTY_WINDOW;
        win.kind = kind;
        win.x = x;
        win.y = y;
        win.w = w;
        win.h = h;
        win.set_title(title_for(kind));
        if kind == KIND_TERMINAL {
            win.append_str(b"WinFromRust Terminal 0.1.0\n");
            win.append_str(b"Type HELP and press ENTER.\n> ");
        } else if kind == KIND_NOTEPAD {
            win.append_str(b"Untitled - start typing here.\n");
        }
        win
    }

    pub fn set_title(&mut self, s: &[u8]) {
        let mut i: usize = 0;
        while i < s.len() && i < self.title.len() {
            self.title[i] = s[i];
            i += 1;
        }
        self.title_len = i;
    }

    pub fn append_byte(&mut self, b: u8) {
        if self.text_len < self.text.len() {
            self.text[self.text_len] = b;
            self.text_len += 1;
        }
    }

    pub fn append_str(&mut self, s: &[u8]) {
        let mut i: usize = 0;
        while i < s.len() {
            self.append_byte(s[i]);
            i += 1;
        }
    }

    pub fn backspace(&mut self) {
        if self.text_len > 0 {
            self.text_len -= 1;
        }
    }

    pub fn clear_text(&mut self) {
        self.text_len = 0;
    }

    pub fn is_textual(&self) -> bool {
        self.kind == KIND_NOTEPAD || self.kind == KIND_TERMINAL
    }

    pub fn draw(&self, focused: bool) {
        let title_attr = if focused {
            vga::ATTR_TITLE_FOCUSED
        } else {
            vga::ATTR_TITLE_UNFOCUSED
        };
        vga::draw_box(
            self.x,
            self.y,
            self.w,
            self.h,
            vga::ATTR_WINDOW_BODY,
            title_attr,
            &self.title[..self.title_len],
        );

        let inner_x = self.x + 1;
        let inner_y = self.y + 2;
        match self.kind {
            KIND_EXPLORER => self.draw_lines(inner_x, inner_y, EXPLORER_LINES),
            KIND_ABOUT => self.draw_lines(inner_x, inner_y, ABOUT_LINES),
            _ => self.draw_text(inner_x, inner_y),
        }
    }

    fn draw_lines(&self, x: usize, y: usize, lines: &[&[u8]]) {
        let max_y = self.y + self.h - 1;
        let mut row = y;
        let mut i: usize = 0;
        while i < lines.len() {
            if row >= max_y {
                break;
            }
            vga::text_clipped(x, row, self.x + self.w - 1, lines[i], vga::ATTR_WINDOW_BODY);
            row += 1;
            i += 1;
        }
    }

    fn draw_text(&self, x: usize, y: usize) {
        let max_x = self.x + self.w - 1;
        let max_y = self.y + self.h - 1;
        let mut cx = x;
        let mut cy = y;
        let mut i: usize = 0;
        while i < self.text_len {
            let b = self.text[i];
            i += 1;
            if cy >= max_y {
                break;
            }
            if b == b'\n' {
                cx = x;
                cy += 1;
            } else if b == b'\r' || b == b'\t' {
                // TAB advances to the next multiple-of-4 column.
                if b == b'\t' {
                    cx += 1;
                    while cx < max_x && (cx - x) & 3 != 0 {
                        cx += 1;
                    }
                }
            } else if b == 8 {
                // backspace already removed the byte from the buffer
            } else if b >= 32 && b < 127 {
                vga::put_char(cx, cy, b, vga::ATTR_WINDOW_BODY);
                cx += 1;
                if cx >= max_x {
                    cx = x;
                    cy += 1;
                }
            }
        }
    }
}

const EXPLORER_LINES: &[&[u8]] = &[
    b"[DIR ]  WINDOWS",
    b"[DIR ]  SYSTEM32",
    b"[DIR ]  USERS",
    b"[DIR ]  PROGRAM FILES",
    b"        readme.txt      2 KB",
    b"        boot.ini          1 KB",
    b"        winfromrust.sys 128 KB",
    b"",
    b"6 object(s) - C:\\WINFROMRUST",
];

const ABOUT_LINES: &[&[u8]] = &[
    b"WinFromRust OS 0.1.0",
    b"",
    b"Kernel ......... C + Assembly (GRUB Multiboot)",
    b"Window Manager . Rust (no_std staticlib)",
    b"Display ........ VGA text mode 80x25",
    b"",
    b"Controls:",
    b"  TAB ....... focus next window",
    b"  Arrows .... move window / Start menu",
    b"  F1 ........ Start menu",
    b"  F2 ........ close window",
    b"  F3 ........ new window",
    b"  F4 ........ change app (Notepad/Terminal/...)",
    b"  F5 / F6 ... shrink / grow window",
    b"  Typing .... goes to Notepad / Terminal",
];
