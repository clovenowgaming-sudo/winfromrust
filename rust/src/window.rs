//! A single desktop window owned by the Rust window manager.

use crate::vga;

pub const KIND_NOTEPAD: u8 = 0;
pub const KIND_TERMINAL: u8 = 1;
pub const KIND_EXPLORER: u8 = 2;
pub const KIND_ABOUT: u8 = 3;
pub const KIND_BROWSER: u8 = 4;
pub const KIND_DOWNLOADER: u8 = 5;
pub const KIND_JS: u8 = 6;
pub const KIND_TASKMGR: u8 = 7;
pub const KIND_DOOM: u8 = 8;
pub const KIND_MINECRAFT: u8 = 9;

const MAX_TEXT: usize = 4096;

#[derive(Clone, Copy)]
pub struct Window {
    pub x: usize,
    pub y: usize,
    pub w: usize,
    pub h: usize,
    pub kind: u8,
    pub title: [u8; 28],
    pub title_len: usize,
    /// Main editable text (Notepad program / Terminal log / JS source).
    pub text: [u8; MAX_TEXT],
    pub text_len: usize,
    /// Per-app selection index and UI mode flag.
    pub sel: usize,
    pub mode: u8,
    /// Scroll line for Browser.
    pub scroll: usize,
    /// Browser/Downloader URL or Notepad return path scratch.
    pub input: [u8; 128],
    pub input_len: usize,
    /// Explorer current directory / opened file path (Notepad).
    pub path: [u8; 64],
    pub path_len: usize,
    /// Status / secondary output area (JS output, Notepad "saved").
    pub out: [u8; 2048],
    pub out_len: usize,
    /// Game state (Doom player pos/angle, Minecraft player tile/facing).
    pub px: i32,
    pub py: i32,
    pub pa: i32,
    pub hp: u16,
    pub ammo: u16,
    pub score: u16,
    pub misc: u16,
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
    sel: 0,
    mode: 0,
    scroll: 0,
    input: [0; 128],
    input_len: 0,
    path: [0; 64],
    path_len: 0,
    out: [0; 2048],
    out_len: 0,
    px: 0,
    py: 0,
    pa: 0,
    hp: 0,
    ammo: 0,
    score: 0,
    misc: 0,
};

fn title_for(kind: u8) -> &'static [u8] {
    match kind {
        KIND_TERMINAL => b"WinFromRust Terminal",
        KIND_EXPLORER => b"File Explorer - C:\\",
        KIND_BROWSER => b"Browser - WinFromRust",
        KIND_DOWNLOADER => b"File Downloader",
        KIND_JS => b"JS Console (F7=Run)",
        KIND_TASKMGR => b"Task Manager",
        KIND_DOOM => b"DOOM Raycaster",
        KIND_MINECRAFT => b"Minecraft Launcher",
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
        match kind {
            KIND_TERMINAL => {
                win.append_str(b"WinFromRust Terminal 0.2.0\n");
                win.append_str(b"Type HELP and press ENTER.\n> ");
            }
            KIND_NOTEPAD => {
                win.append_str(b"Untitled - start typing here. F7 saves.\n");
            }
            KIND_EXPLORER => {
                win.set_path(b"C:\\");
            }
            KIND_BROWSER => {
                win.set_input(b"http://example.com/");
            }
            KIND_DOWNLOADER => {
                win.set_input(b"http://example.com/");
                win.append_str(b"WinFromRust Downloader\n");
                win.append_str(b"Type a URL below, press ENTER. Files go to C:\\DOWNLOADS\n");
            }
            KIND_JS => {
                win.append_str(b"var name = \"WinFromRust\";\n");
                win.append_str(b"var x = 21;\n");
                win.append_str(b"if (x > 10) { print(\"JS engine ready\"); }\n");
                win.append_str(b"var i = 0;\n");
                win.append_str(b"while (i < 3) { print(i * 7); i = i + 1; }\n");
                win.append_str(b"print(\"Hi \" + name);\n");
                win.append_out_str(b"Press F7 to run this program.\n");
            }
            KIND_DOOM => {
                win.px = 2560; // 2.5 cells (1024 units per cell)
                win.py = 2560;
                win.pa = 0;
                win.hp = 100;
                win.ammo = 50;
            }
            KIND_MINECRAFT => {
                win.px = 12;
                win.py = 7;
                win.pa = 1;
            }
            _ => {}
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

    pub fn append_usize(&mut self, mut v: usize) {
        let mut digits = [0u8; 20];
        let mut n = 0usize;
        if v == 0 {
            self.append_byte(b'0');
            return;
        }
        while v > 0 && n < digits.len() {
            digits[n] = b'0' + (v % 10) as u8;
            v /= 10;
            n += 1;
        }
        while n > 0 {
            n -= 1;
            self.append_byte(digits[n]);
        }
    }

    pub fn append_i32(&mut self, v: i32) {
        if v < 0 {
            self.append_byte(b'-');
            self.append_usize((-(v as i64)) as usize);
        } else {
            self.append_usize(v as usize);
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

    // -- input field (URL) ---------------------------------------------------
    pub fn set_input(&mut self, s: &[u8]) {
        let mut i = 0usize;
        while i < s.len() && i < self.input.len() {
            self.input[i] = s[i];
            i += 1;
        }
        self.input_len = i;
    }

    pub fn append_input_byte(&mut self, b: u8) {
        if self.input_len < self.input.len() {
            self.input[self.input_len] = b;
            self.input_len += 1;
        }
    }

    pub fn backspace_input(&mut self) {
        if self.input_len > 0 {
            self.input_len -= 1;
        }
    }

    // -- path field ------------------------------------------------------------
    pub fn set_path(&mut self, s: &[u8]) {
        let mut i = 0usize;
        while i < s.len() && i < self.path.len() {
            self.path[i] = s[i];
            i += 1;
        }
        self.path_len = i;
    }

    pub fn path_slice(&self) -> &[u8] {
        &self.path[..self.path_len]
    }

    // -- secondary output --------------------------------------------------------
    pub fn append_out_byte(&mut self, b: u8) {
        if self.out_len < self.out.len() {
            self.out[self.out_len] = b;
            self.out_len += 1;
        }
    }

    pub fn append_out_str(&mut self, s: &[u8]) {
        let mut i = 0usize;
        while i < s.len() {
            self.append_out_byte(s[i]);
            i += 1;
        }
    }

    pub fn clear_out(&mut self) {
        self.out_len = 0;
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
            KIND_EXPLORER => crate::fs::draw_explorer(self),
            KIND_ABOUT => self.draw_lines(inner_x, inner_y, ABOUT_LINES),
            KIND_BROWSER => crate::browser::draw_browser(self),
            KIND_DOWNLOADER => crate::browser::draw_downloader(self),
            KIND_JS => crate::js::draw_js(self),
            KIND_DOOM => crate::doom::draw_doom(self),
            KIND_MINECRAFT => crate::mc::draw_mc(self),
            _ => {
                self.draw_buffer(&self.text[..self.text_len], inner_x, inner_y,
                                   self.x + self.w - 1, self.y + self.h - 1, 0);
                if self.out_len > 0 {
                    // Status line on the last interior row.
                    let row = self.y + self.h - 2;
                    let mut i = 0usize;
                    while i < self.out_len && self.out[i] != b'\n' {
                        let b = self.out[i];
                        if b >= 32 && b < 127 {
                            if inner_x + i >= self.x + self.w - 1 {
                                break;
                            }
                            vga::put_char(inner_x + i, row, b, vga::ATTR_WINDOW_BODY);
                        }
                        i += 1;
                    }
                }
            }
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

    /// Draw a byte buffer with word-fill wrapping, skipping `skip_lines`
    /// wrapped lines first. `max_y` is exclusive.
    pub fn draw_buffer(&self, buf: &[u8], x: usize, y: usize, max_x: usize,
                       max_y: usize, skip_lines: usize) {
        let mut cx = x;
        let mut cy = y;
        let mut line: usize = 0;
        let mut i: usize = 0;
        while i < buf.len() {
            let b = buf[i];
            i += 1;
            if cy >= max_y && line >= skip_lines {
                break;
            }
            if b == b'\n' {
                cx = x;
                line += 1;
                if line == skip_lines {
                    cy = y;
                } else if line > skip_lines {
                    cy += 1;
                }
            } else if b == b'\r' {
                // ignored
            } else if b == b'\t' {
                cx += 1;
                while cx < max_x && (cx - x) & 3 != 0 {
                    cx += 1;
                }
                if cx >= max_x {
                    cx = x;
                    line += 1;
                    if line == skip_lines {
                        cy = y;
                    } else if line > skip_lines {
                        cy += 1;
                    }
                }
            } else if b >= 32 && b < 127 {
                if cx >= max_x {
                    cx = x;
                    line += 1;
                    if line == skip_lines {
                        cy = y;
                    } else if line > skip_lines {
                        cy += 1;
                    }
                }
                if line >= skip_lines && cy < max_y {
                    vga::put_char(cx, cy, b, vga::ATTR_WINDOW_BODY);
                }
                cx += 1;
            }
        }
    }

    /// Number of wrapped lines `buf` needs at `width` columns.
    pub fn count_wrapped_lines(buf: &[u8], width: usize) -> usize {
        if width == 0 {
            return 1;
        }
        let mut lines: usize = 1;
        let mut col: usize = 0;
        let mut i: usize = 0;
        while i < buf.len() {
            let b = buf[i];
            i += 1;
            if b == b'\n' {
                lines += 1;
                col = 0;
            } else if b == b'\t' {
                col += 1;
                while col < width && col & 3 != 0 {
                    col += 1;
                }
                if col >= width {
                    lines += 1;
                    col = 0;
                }
            } else if b >= 32 && b < 127 {
                if col >= width {
                    lines += 1;
                    col = 0;
                }
                col += 1;
            }
        }
        lines
    }
}

const ABOUT_LINES: &[&[u8]] = &[
    b"WinFromRust OS 0.2.0",
    b"",
    b"Kernel ..... C + Assembly (GRUB Multiboot)",
    b"Apps ....... Rust (no_std staticlib)",
    b"Network .... C stack: e1000 + ARP/IP/TCP/DNS",
    b"JS engine .. Rust subset interpreter (F7 run)",
    b"",
    b"Controls:",
    b"  TAB ....... focus next window",
    b"  Arrows .... move window / navigate apps",
    b"  F1 ........ Start menu (all apps)",
    b"  F2 ........ close window / kill task",
    b"  F3 ........ new window",
    b"  F4 ........ change app",
    b"  F5 / F6 ... shrink / grow window",
    b"  F7 ........ run JS / reload / save",
    b"  F8 ........ edit URL in Browser",
];
