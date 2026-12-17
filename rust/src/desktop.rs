//! Desktop state: windows, Start menu, taskbar and clock.
//! All logic is plain core Rust (no alloc) so it links cleanly
//! into the freestanding C kernel. Division/modulo are avoided:
//! the clock is advanced by counting 100 Hz timer ticks.

use crate::vga;
use crate::window::{
    Window, EMPTY_WINDOW, KIND_ABOUT, KIND_EXPLORER, KIND_NOTEPAD, KIND_TERMINAL,
};

const MAX_WINDOWS: usize = 6;
const TASKBAR_Y: usize = 23;
const START_ITEMS: &[&[u8]] = &[
    b"  Notepad",
    b"  Terminal",
    b"  File Explorer",
    b"  About WinFromRust",
    b"  ------------------",
    b"  Shut Down",
];
const START_COUNT: usize = 6;

pub struct Desktop {
    windows: [Window; MAX_WINDOWS],
    count: usize,
    focused: usize,
    created: usize,
    start_open: bool,
    start_sel: usize,
    halted: bool,
    last_ticks: u32,
    clock_h: u8,
    clock_m: u8,
    clock_s: u8,
}

impl Desktop {
    pub const fn new() -> Desktop {
        Desktop {
            windows: [EMPTY_WINDOW; MAX_WINDOWS],
            count: 0,
            focused: 0,
            created: 0,
            start_open: false,
            start_sel: 0,
            halted: false,
            last_ticks: 0,
            clock_h: 0,
            clock_m: 0,
            clock_s: 0,
        }
    }

    pub fn init(&mut self) {
        self.add_window(KIND_TERMINAL);
        self.add_window(KIND_NOTEPAD);
        self.draw();
    }

    pub fn is_halted(&self) -> bool {
        self.halted
    }

    // -- window management --------------------------------------------------

    fn size_for(kind: u8) -> (usize, usize) {
        match kind {
            KIND_EXPLORER => (52, 14),
            KIND_ABOUT => (50, 19),
            KIND_TERMINAL => (54, 13),
            _ => (44, 12),
        }
    }

    fn add_window(&mut self, kind: u8) {
        if self.count >= MAX_WINDOWS {
            return;
        }
        let idx = self.count;
        // Deterministic cascading position (no division needed).
        let mut off_x = (idx * 5) & 31;
        while off_x >= 20 {
            off_x -= 20;
        }
        let off_y = (idx * 2) & 7;
        let (w, h) = Self::size_for(kind);
        self.windows[idx] = Window::new(kind, 4 + off_x, 1 + off_y, w, h);
        self.count += 1;
        self.focused = idx;
        self.created += 1;
    }

    fn close_focused(&mut self) {
        if self.count == 0 {
            return;
        }
        let mut i = self.focused;
        while i + 1 < self.count {
            self.windows[i] = self.windows[i + 1];
            i += 1;
        }
        self.count -= 1;
        if self.count == 0 {
            self.focused = 0;
        } else if self.focused >= self.count {
            self.focused = self.count - 1;
        }
    }

    fn focus_next(&mut self) {
        if self.count == 0 {
            return;
        }
        self.focused += 1;
        if self.focused >= self.count {
            self.focused = 0;
        }
    }

    fn cycle_app(&mut self) {
        if self.count == 0 {
            return;
        }
        let win = &mut self.windows[self.focused];
        let next = if win.kind >= KIND_ABOUT {
            KIND_NOTEPAD
        } else {
            win.kind + 1
        };
        let (x, y, w, h) = (win.x, win.y, win.w, win.h);
        self.windows[self.focused] = Window::new(next, x, y, w, h);
    }

    // -- movement / resize ----------------------------------------------------

    fn move_up(&mut self) {
        if self.count == 0 {
            return;
        }
        let win = &mut self.windows[self.focused];
        if win.y > 0 {
            win.y -= 1;
        }
    }

    fn move_down(&mut self) {
        if self.count == 0 {
            return;
        }
        let win = &mut self.windows[self.focused];
        if win.y + win.h < TASKBAR_Y {
            win.y += 1;
        }
    }

    fn move_left(&mut self) {
        if self.count == 0 {
            return;
        }
        let win = &mut self.windows[self.focused];
        if win.x > 0 {
            win.x -= 1;
        }
    }

    fn move_right(&mut self) {
        if self.count == 0 {
            return;
        }
        let win = &mut self.windows[self.focused];
        if win.x + win.w < vga::COLS {
            win.x += 1;
        }
    }

    fn shrink(&mut self) {
        if self.count == 0 {
            return;
        }
        let win = &mut self.windows[self.focused];
        if win.w > 14 {
            win.w -= 2;
        }
        if win.h > 6 {
            win.h -= 1;
        }
    }

    fn grow(&mut self) {
        if self.count == 0 {
            return;
        }
        let win = &mut self.windows[self.focused];
        if win.x + win.w + 2 <= vga::COLS {
            win.w += 2;
        }
        if win.y + win.h + 1 <= TASKBAR_Y {
            win.h += 1;
        }
    }

    // -- Start menu -------------------------------------------------------------

    fn start_up(&mut self) {
        if self.start_sel == 0 {
            self.start_sel = START_COUNT - 1;
        } else {
            self.start_sel -= 1;
        }
    }

    fn start_down(&mut self) {
        self.start_sel += 1;
        if self.start_sel >= START_COUNT {
            self.start_sel = 0;
        }
    }

    fn activate_start(&mut self) {
        match self.start_sel {
            0 => self.add_window(KIND_NOTEPAD),
            1 => self.add_window(KIND_TERMINAL),
            2 => self.add_window(KIND_EXPLORER),
            3 => self.add_window(KIND_ABOUT),
            5 => {
                self.halted = true;
                self.start_open = false;
                self.draw_shutdown();
                return;
            }
            _ => {}
        }
        self.start_open = false;
    }

    // -- Terminal commands --------------------------------------------------------

    fn exec_terminal(&mut self) {
        if self.count == 0 {
            return;
        }
        let idx = self.focused;
        if self.windows[idx].kind != KIND_TERMINAL {
            return;
        }
        // Snapshot the current line (after the last '\n').
        let end = self.windows[idx].text_len;
        let mut start = end;
        while start > 0 && self.windows[idx].text[start - 1] != b'\n' {
            start -= 1;
        }
        let mut cmd: [u8; 64] = [0; 64];
        let mut cmd_len: usize = 0;
        let mut i = start;
        while i < end && cmd_len < cmd.len() {
            let mut b = self.windows[idx].text[i];
            if b >= b'a' && b <= b'z' {
                b -= 32;
            }
            cmd[cmd_len] = b;
            cmd_len += 1;
            i += 1;
        }
        let line = &cmd[..cmd_len];
        let arg_start = start + 5;
        let is_clear = eq_bytes(line, b"CLEAR");

        if is_clear {
            self.windows[idx].clear_text();
            self.windows[idx].append_str(b"WinFromRust Terminal\n> ");
            return;
        }

        self.windows[idx].append_str(b"\n");
        if eq_bytes(line, b"HELP") {
            self.windows[idx].append_str(
                b"Commands: HELP, VER, DATE, ECHO <text>, CLEAR\n",
            );
            self.windows[idx].append_str(
                b"F1 Start - F2 Close - F3 New - F4 Change app\n",
            );
        } else if eq_bytes(line, b"VER") {
            self.windows[idx].append_str(b"WinFromRust OS 0.1.0\n");
        } else if eq_bytes(line, b"DATE") {
            self.windows[idx].append_str(b"Uptime clock is on the taskbar (right).\n");
        } else if starts_with(line, b"ECHO ") {
            let mut j = arg_start;
            while j < end {
                let b = self.windows[idx].text[j];
                self.windows[idx].append_byte(b);
                j += 1;
            }
            self.windows[idx].append_str(b"\n");
        } else if cmd_len > 0 {
            self.windows[idx].append_str(b"Unknown command. Type HELP\n");
        }
        self.windows[idx].append_str(b"> ");
    }

    // -- input ----------------------------------------------------------------------

    pub fn handle_key(&mut self, key: i32) {
        if self.halted {
            return;
        }
        match key {
            9 => self.focus_next(),        // TAB
            27 => {
                // ESC
                if self.start_open {
                    self.start_open = false;
                } else {
                    self.close_focused();
                }
            }
            -9 => self.start_open = !self.start_open, // F1
            -10 => self.close_focused(),              // F2
            -11 => {
                // F3: new window, cycling through the apps
                let kind = match self.created & 3 {
                    1 => KIND_TERMINAL,
                    2 => KIND_EXPLORER,
                    3 => KIND_ABOUT,
                    _ => KIND_NOTEPAD,
                };
                self.add_window(kind);
            }
            -12 => self.cycle_app(),                  // F4
            -13 => self.shrink(),                     // F5
            -14 => self.grow(),                       // F6
            -1 => {
                if self.start_open {
                    self.start_up();
                } else {
                    self.move_up();
                }
            }
            -2 => {
                if self.start_open {
                    self.start_down();
                } else {
                    self.move_down();
                }
            }
            -3 => {
                if !self.start_open {
                    self.move_left();
                }
            }
            -4 => {
                if !self.start_open {
                    self.move_right();
                }
            }
            13 => {
                // ENTER
                if self.start_open {
                    self.activate_start();
                    if self.halted {
                        return;
                    }
                } else if self.count > 0
                    && self.windows[self.focused].kind == KIND_TERMINAL
                {
                    self.exec_terminal();
                } else if self.count > 0 && self.windows[self.focused].is_textual() {
                    self.windows[self.focused].append_byte(b'\n');
                }
            }
            8 => {
                // BACKSPACE
                if self.count > 0 && self.windows[self.focused].is_textual() {
                    self.windows[self.focused].backspace();
                }
            }
            _ => {
                if key >= 32 && key < 127 && !self.start_open && self.count > 0 {
                    let b = key as u8;
                    if self.windows[self.focused].is_textual() {
                        self.windows[self.focused].append_byte(b);
                    }
                }
            }
        }
        self.draw();
    }

    pub fn tick(&mut self, ticks: u32) {
        if self.halted {
            return;
        }
        if ticks < self.last_ticks {
            self.last_ticks = ticks;
            return;
        }
        let mut elapsed = ticks - self.last_ticks;
        self.last_ticks = ticks;
        let mut changed = false;
        while elapsed >= 100 {
            elapsed -= 100;
            changed = true;
            self.clock_s += 1;
            if self.clock_s >= 60 {
                self.clock_s = 0;
                self.clock_m += 1;
                if self.clock_m >= 60 {
                    self.clock_m = 0;
                    self.clock_h += 1;
                    if self.clock_h >= 24 {
                        self.clock_h = 0;
                    }
                }
            }
        }
        if changed {
            self.draw();
        }
    }

    // -- drawing -----------------------------------------------------------------------

    pub fn draw(&self) {
        if self.halted {
            self.draw_shutdown();
            return;
        }
        vga::clear(vga::ATTR_DESKTOP);
        self.draw_icons();
        // Unfocused windows first, focused window on top.
        let mut i: usize = 0;
        while i < self.count {
            if i != self.focused {
                self.windows[i].draw(false);
            }
            i += 1;
        }
        if self.count > 0 {
            self.windows[self.focused].draw(true);
        }
        if self.start_open {
            self.draw_start();
        }
        self.draw_taskbar();
    }

    fn draw_icons(&self) {
        vga::text(1, 1, b"[PC]", vga::ATTR_DESKTOP);
        vga::text(1, 2, b"My Computer", vga::ATTR_DESKTOP);
        vga::text(1, 4, b"[>_]", vga::ATTR_DESKTOP);
        vga::text(1, 5, b"Terminal", vga::ATTR_DESKTOP);
        vga::text(1, 7, b"[Doc]", vga::ATTR_DESKTOP);
        vga::text(1, 8, b"Notepad", vga::ATTR_DESKTOP);
        vga::text(58, 1, b"WinFromRust OS", vga::ATTR_DESKTOP);
        vga::text(58, 2, b"0.1.0 - from scratch", vga::ATTR_DESKTOP);
    }

    fn draw_start(&self) {
        let y = TASKBAR_Y - 13;
        vga::draw_box(0, y, 26, 13, vga::ATTR_TASKBAR, vga::ATTR_TITLE_FOCUSED, b"Start");
        let mut i: usize = 0;
        while i < START_COUNT {
            let attr = if i == self.start_sel {
                vga::ATTR_MENU_SELECTED
            } else {
                vga::ATTR_TASKBAR
            };
            if i == self.start_sel {
                vga::fill_rect(1, y + 2 + i, 24, 1, b' ', attr);
            }
            vga::text_clipped(2, y + 2 + i, 25, START_ITEMS[i], attr);
            i += 1;
        }
    }

    fn draw_taskbar(&self) {
        vga::fill_rect(0, TASKBAR_Y, vga::COLS, 2, b' ', vga::ATTR_TASKBAR);

        // Start button.
        vga::fill_rect(0, TASKBAR_Y, 10, 1, b' ', vga::ATTR_START_BUTTON);
        vga::text(1, TASKBAR_Y, b"Start", vga::ATTR_START_BUTTON);

        // One button per open window.
        let mut bx: usize = 11;
        let mut i: usize = 0;
        while i < self.count {
            if bx + 13 > 66 {
                break;
            }
            let attr = if i == self.focused {
                vga::ATTR_BUTTON_PRESSED
            } else {
                vga::ATTR_TASKBAR
            };
            let win = &self.windows[i];
            let take = if win.title_len > 9 { 9 } else { win.title_len };
            vga::put_char(bx, TASKBAR_Y, b'[', attr);
            vga::text_clipped(bx + 1, TASKBAR_Y, bx + 10, &win.title[..take], attr);
            vga::put_char(bx + 10, TASKBAR_Y, b']', attr);
            bx += 13;
            i += 1;
        }

        // Clock (HH:MM:SS plus padding), right aligned.
        self.draw_two_digits(68, TASKBAR_Y, self.clock_h);
        vga::put_char(70, TASKBAR_Y, b':', vga::ATTR_TASKBAR);
        self.draw_two_digits(71, TASKBAR_Y, self.clock_m);
        vga::put_char(73, TASKBAR_Y, b':', vga::ATTR_TASKBAR);
        self.draw_two_digits(74, TASKBAR_Y, self.clock_s);

        vga::text(
            1,
            TASKBAR_Y + 1,
            b"TAB focus | Arrows move | F1 Start | F2 Close | F3 New | F5/F6 Resize",
            vga::ATTR_TASKBAR,
        );
    }

    fn draw_two_digits(&self, x: usize, y: usize, value: u8) {
        vga::put_char(x, y, tens_digit(value), vga::ATTR_TASKBAR);
        vga::put_char(x + 1, y, ones_digit(value), vga::ATTR_TASKBAR);
    }

    fn draw_shutdown(&self) {
        vga::clear(vga::ATTR_DESKTOP);
        vga::text(14, 9, b"WinFromRust is shutting down...", vga::ATTR_DESKTOP);
        vga::text(14, 11, b"Please wait, then power off the machine", vga::ATTR_DESKTOP);
        vga::text(14, 12, b"(close QEMU / press the power button).", vga::ATTR_DESKTOP);
    }
}

fn eq_bytes(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut i: usize = 0;
    while i < a.len() {
        if a[i] != b[i] {
            return false;
        }
        i += 1;
    }
    true
}

fn starts_with(s: &[u8], prefix: &[u8]) -> bool {
    if s.len() < prefix.len() {
        return false;
    }
    eq_bytes(&s[..prefix.len()], prefix)
}

fn tens_digit(mut v: u8) -> u8 {
    let mut tens: u8 = 0;
    while v >= 10 {
        v -= 10;
        tens += 1;
    }
    b"0123456789"[tens as usize]
}

fn ones_digit(mut v: u8) -> u8 {
    while v >= 10 {
        v -= 10;
    }
    b"0123456789"[v as usize]
}
