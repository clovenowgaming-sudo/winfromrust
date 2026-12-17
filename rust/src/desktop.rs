//! Desktop state: windows, Start menu, taskbar and clock.
//! All logic is plain core Rust (no alloc) so it links cleanly
//! into the freestanding C kernel. Division/modulo are avoided:
//! the clock is advanced by counting 100 Hz timer ticks.

use crate::browser;
use crate::doom;
use crate::fs;
use crate::js;
use crate::mc;
use crate::net;
use crate::vga;
use crate::window::{
    Window, EMPTY_WINDOW, KIND_ABOUT, KIND_BROWSER, KIND_DOOM, KIND_DOWNLOADER,
    KIND_EXPLORER, KIND_JS, KIND_MINECRAFT, KIND_NOTEPAD, KIND_TASKMGR, KIND_TERMINAL,
};

const MAX_WINDOWS: usize = 8;
const TASKBAR_Y: usize = 23;
const START_ITEMS: &[&[u8]] = &[
    b"  Notepad",
    b"  Terminal",
    b"  Browser",
    b"  Downloader",
    b"  File Explorer",
    b"  JS Console",
    b"  Task Manager",
    b"  DOOM Raycaster",
    b"  Minecraft Launcher",
    b"  About WinFromRust",
    b"  ------------------",
    b"  Shut Down",
];
const START_COUNT: usize = 12;

const ALL_KINDS: [u8; 10] = [
    KIND_NOTEPAD, KIND_TERMINAL, KIND_EXPLORER, KIND_BROWSER, KIND_DOWNLOADER,
    KIND_JS, KIND_TASKMGR, KIND_DOOM, KIND_MINECRAFT, KIND_ABOUT,
];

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
    mouse_x: i32,
    mouse_y: i32,
    mouse_btn: i32,
    mouse_acc_x: i32,
    mouse_acc_y: i32,
    drag_idx: i32,
    drag_off_x: i32,
    drag_off_y: i32,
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
            mouse_x: 40,
            mouse_y: 12,
            mouse_btn: 0,
            mouse_acc_x: 0,
            mouse_acc_y: 0,
            drag_idx: -1,
            drag_off_x: 0,
            drag_off_y: 0,
        }
    }

    pub fn init(&mut self) {
        fs::fs_init();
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
            KIND_BROWSER => (72, 20),
            KIND_DOOM => (76, 21),
            KIND_MINECRAFT => (72, 20),
            KIND_JS => (64, 21),
            KIND_EXPLORER => (56, 18),
            KIND_DOWNLOADER => (64, 16),
            KIND_TASKMGR => (56, 17),
            KIND_ABOUT => (56, 21),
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
        let mut x = 4 + off_x;
        if x + w > 79 {
            x = 79 - w;
        }
        self.windows[idx] = Window::new(kind, x, 1 + off_y, w, h);
        self.count += 1;
        self.focused = idx;
        self.created += 1;
    }

    fn open_file_entry(&mut self, entry_idx: usize) {
        self.add_window(KIND_NOTEPAD);
        let widx = self.focused;
        let mut path = [0u8; 64];
        let plen = fs::entry_path(entry_idx, &mut path);
        self.windows[widx].set_path(&path[..plen]);
        // Title = file name after the last backslash.
        let mut name_start = 0usize;
        let mut i = 0usize;
        while i < plen {
            if path[i] == b'\\' {
                name_start = i + 1;
            }
            i += 1;
        }
        self.windows[widx].set_title(&path[name_start..plen]);
        let n = fs::copy_entry_data(entry_idx, &mut self.windows[widx].text);
        self.windows[widx].text_len = n;
    }

    fn close_index(&mut self, idx: usize) {
        if idx >= self.count {
            return;
        }
        let mut i = idx;
        while i + 1 < self.count {
            self.windows[i] = self.windows[i + 1];
            i += 1;
        }
        self.count -= 1;
        if self.count == 0 {
            self.focused = 0;
        } else {
            if idx < self.focused {
                self.focused -= 1;
            }
            if self.focused >= self.count {
                self.focused = self.count - 1;
            }
        }
    }

    fn close_focused(&mut self) {
        if self.count > 0 {
            let idx = self.focused;
            self.close_index(idx);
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
        let current = self.windows[self.focused].kind;
        let mut pos: usize = 0;
        let mut found = false;
        let mut i = 0usize;
        while i < ALL_KINDS.len() {
            if ALL_KINDS[i] == current {
                pos = i;
                found = true;
            }
            i += 1;
        }
        let next_pos = if !found {
            0
        } else if pos + 1 >= ALL_KINDS.len() {
            0
        } else {
            pos + 1
        };
        let next = ALL_KINDS[next_pos];
        let (x, y, w, h) = {
            let win = &self.windows[self.focused];
            (win.x, win.y, win.w, win.h)
        };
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
            2 => self.add_window(KIND_BROWSER),
            3 => self.add_window(KIND_DOWNLOADER),
            4 => self.add_window(KIND_EXPLORER),
            5 => self.add_window(KIND_JS),
            6 => self.add_window(KIND_TASKMGR),
            7 => self.add_window(KIND_DOOM),
            8 => self.add_window(KIND_MINECRAFT),
            9 => self.add_window(KIND_ABOUT),
            11 => {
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
        let mut cmd: [u8; 96] = [0; 96];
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
        let is_clear = eq_bytes(line, b"CLEAR");

        if is_clear {
            self.windows[idx].clear_text();
            self.windows[idx].append_str(b"WinFromRust Terminal 0.2.0\n> ");
            return;
        }

        self.windows[idx].append_str(b"\n");
        if eq_bytes(line, b"HELP") {
            self.windows[idx].append_str(
                b"Commands: HELP, VER, DATE, DIR [path], OPEN <app>,\n\
PING <ip>, ECHO <text>, CLEAR, SHUTDOWN\n");
            self.windows[idx].append_str(
                b"Apps: NOTEPAD BROWSER DOWNLOADER EXPLORER JS\n\
TASKMGR DOOM MINECRAFT TERMINAL ABOUT\n");
        } else if eq_bytes(line, b"VER") {
            self.windows[idx].append_str(b"WinFromRust OS 0.2.0\n");
        } else if starts_with(line, b"DIR") {
            // Optional path argument from the original (mixed-case) line.
            let mut path = [0u8; 64];
            let mut plen = 0usize;
            let mut j = start + 3;
            while j < end && (self.windows[idx].text[j] == b' ' || self.windows[idx].text[j] == b'\t') {
                j += 1;
            }
            while j < end && plen < path.len() {
                path[plen] = self.windows[idx].text[j];
                plen += 1;
                j += 1;
            }
            if plen == 0 {
                let d = b"C:\\";
                let mut t = 0usize;
                while t < d.len() {
                    path[t] = d[t];
                    t += 1;
                }
                plen = t;
            }
            self.windows[idx].append_str(b"Directory of ");
            self.windows[idx].append_str(&path[..plen]);
            self.windows[idx].append_str(b"\n");
            fs::append_dir_listing(&mut self.windows[idx], &path[..plen]);
        } else if starts_with(line, b"OPEN ") {
            let mut a0 = 5usize;
            while a0 < line.len() && line[a0] == b' ' {
                a0 += 1;
            }
            let mut a1 = line.len();
            while a1 > a0 && line[a1 - 1] == b' ' {
                a1 -= 1;
            }
            let arg = &line[a0..a1];
            let kind: u8 = if eq_bytes(arg, b"NOTEPAD") {
                KIND_NOTEPAD
            } else if eq_bytes(arg, b"TERMINAL") {
                KIND_TERMINAL
            } else if eq_bytes(arg, b"BROWSER") {
                KIND_BROWSER
            } else if eq_bytes(arg, b"DOWNLOADER") || eq_bytes(arg, b"DOWNLOAD") {
                KIND_DOWNLOADER
            } else if eq_bytes(arg, b"EXPLORER") || eq_bytes(arg, b"FILES") {
                KIND_EXPLORER
            } else if eq_bytes(arg, b"JS") {
                KIND_JS
            } else if eq_bytes(arg, b"TASKMGR") || eq_bytes(arg, b"TASKMANAGER") {
                KIND_TASKMGR
            } else if eq_bytes(arg, b"DOOM") {
                KIND_DOOM
            } else if eq_bytes(arg, b"MINECRAFT") || eq_bytes(arg, b"HORIZON") {
                KIND_MINECRAFT
            } else if eq_bytes(arg, b"ABOUT") {
                KIND_ABOUT
            } else {
                255
            };
            if kind != 255 {
                self.add_window(kind);
                self.windows[idx].append_str(b"Opened app.\n");
            } else {
                self.windows[idx].append_str(b"Unknown app name. Type HELP\n");
            }
        } else if starts_with(line, b"PING ") {
            let mut ip = [0u8; 32];
            let mut n = 0usize;
            let mut j = start + 5;
            while j < end && (self.windows[idx].text[j] == b' ') {
                j += 1;
            }
            while j < end && n < ip.len() {
                ip[n] = self.windows[idx].text[j];
                n += 1;
                j += 1;
            }
            match net::ping(&ip[..n]) {
                Some(ticks) => {
                    self.windows[idx].append_str(b"Reply from ");
                    self.windows[idx].append_str(&ip[..n]);
                    self.windows[idx].append_str(b" time=");
                    self.windows[idx].append_usize((ticks * 10) as usize);
                    self.windows[idx].append_str(b"ms\n");
                }
                None => {
                    self.windows[idx].append_str(b"Request timed out (or invalid IPv4)\n");
                }
            }
        } else if eq_bytes(line, b"SHUTDOWN") {
            self.halted = true;
            self.windows[idx].append_str(b"Shutting down...\n");
        } else if eq_bytes(line, b"DATE") {
            let (h, m, s) = (self.clock_h, self.clock_m, self.clock_s);
            self.windows[idx].append_str(b"Uptime ");
            self.windows[idx].append_byte(tens_digit(h));
            self.windows[idx].append_byte(ones_digit(h));
            self.windows[idx].append_byte(b':');
            self.windows[idx].append_byte(tens_digit(m));
            self.windows[idx].append_byte(ones_digit(m));
            self.windows[idx].append_byte(b':');
            self.windows[idx].append_byte(tens_digit(s));
            self.windows[idx].append_byte(ones_digit(s));
            self.windows[idx].append_str(b"\n");
        } else if starts_with(line, b"ECHO ") {
            let mut j = start + 5;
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

    // -- per-app key handlers -----------------------------------------------------

    fn explorer_parent(&mut self, idx: usize) {
        let mut path = [0u8; 64];
        let len = self.windows[idx].path_len;
        let mut i = 0usize;
        while i < len {
            path[i] = self.windows[idx].path[i];
            i += 1;
        }
        if len <= 3 {
            return;
        }
        let mut last: isize = -1;
        let mut j = 0usize;
        while j < len {
            if path[j] == b'\\' {
                last = j as isize;
            }
            j += 1;
        }
        if last < 0 {
            return;
        }
        let new_len = if last <= 2 { 3 } else { last as usize };
        self.windows[idx].set_path(&path[..new_len]);
        self.windows[idx].sel = 0;
        sync_explorer_title(&mut self.windows[idx]);
    }

    fn explorer_open(&mut self, idx: usize) {
        let mut dir = [0u8; 64];
        let dlen = self.windows[idx].path_len;
        let mut i = 0usize;
        while i < dlen {
            dir[i] = self.windows[idx].path[i];
            i += 1;
        }
        let sel = self.windows[idx].sel;
        let entry_idx = match fs::entry_at(&dir[..dlen], sel) {
            Some(v) => v,
            None => return,
        };
        if fs::is_dir(entry_idx) {
            let mut path = [0u8; 64];
            let plen = fs::entry_path(entry_idx, &mut path);
            self.windows[idx].set_path(&path[..plen]);
            self.windows[idx].sel = 0;
            sync_explorer_title(&mut self.windows[idx]);
        } else {
            self.open_file_entry(entry_idx);
        }
    }

    fn explorer_key(&mut self, idx: usize, key: i32) -> bool {
        match key {
            -1 => {
                let win = &mut self.windows[idx];
                if win.sel > 0 {
                    win.sel -= 1;
                }
                true
            }
            -2 => {
                let count = fs::count_dir(self.windows[idx].path_slice());
                let win = &mut self.windows[idx];
                if count > 0 && win.sel + 1 < count {
                    win.sel += 1;
                }
                true
            }
            -3 | 8 => {
                self.explorer_parent(idx);
                true
            }
            -4 | 13 => {
                self.explorer_open(idx);
                true
            }
            -19 => {
                // Delete selected file.
                let mut dir = [0u8; 64];
                let dlen = self.windows[idx].path_len;
                let mut i = 0usize;
                while i < dlen {
                    dir[i] = self.windows[idx].path[i];
                    i += 1;
                }
                let sel = self.windows[idx].sel;
                if let Some(eidx) = fs::entry_at(&dir[..dlen], sel) {
                    if !fs::is_dir(eidx) {
                        fs::delete_entry(eidx);
                    }
                }
                let count = fs::count_dir(&dir[..dlen]);
                let win = &mut self.windows[idx];
                if count == 0 {
                    win.sel = 0;
                } else if win.sel >= count {
                    win.sel = count - 1;
                }
                true
            }
            -11 => {
                // F3: new empty text file in this directory.
                let mut path = [0u8; 64];
                let dlen = self.windows[idx].path_len;
                let mut plen = 0usize;
                let mut i = 0usize;
                while i < dlen && plen < path.len() {
                    path[plen] = self.windows[idx].path[i];
                    plen += 1;
                    i += 1;
                }
                if plen == 0 || path[plen - 1] != b'\\' {
                    if plen < path.len() {
                        path[plen] = b'\\';
                        plen += 1;
                    }
                }
                let name_prefix = b"UNTITLED";
                let mut t = 0usize;
                while t < name_prefix.len() && plen < path.len() {
                    path[plen] = name_prefix[t];
                    plen += 1;
                    t += 1;
                }
                let counter = self.windows[idx].misc;
                push_u16(&mut path, &mut plen, counter);
                let suffix = b".TXT";
                t = 0;
                while t < suffix.len() && plen < path.len() {
                    path[plen] = suffix[t];
                    plen += 1;
                    t += 1;
                }
                if fs::write_file(&path[..plen], b"New text file.\n") {
                    self.windows[idx].misc = self.windows[idx].misc.wrapping_add(1);
                }
                true
            }
            _ => false,
        }
    }

    fn browser_fetch(&mut self, idx: usize, url: &[u8]) {
        browser::set_current_url(url);
        browser::set_page_text(
            b"Loading... (DNS + TCP via e1000)\nPlease wait a few seconds.\n",
        );
        // Window title follows the URL (truncated).
        let mut title = [0u8; 28];
        let mut n = 0usize;
        let prefix = b"Browser: ";
        let mut t = 0usize;
        while t < prefix.len() && n < title.len() {
            title[n] = prefix[t];
            n += 1;
            t += 1;
        }
        t = 0;
        while t < url.len() && n < title.len() {
            title[n] = url[t];
            n += 1;
            t += 1;
        }
        self.windows[idx].set_title(&title[..n]);
        self.draw();
        let _ = browser::fetch(url);
    }

    fn browser_key(&mut self, idx: usize, key: i32) -> bool {
        if self.windows[idx].mode == 1 {
            // Editing the URL field.
            return match key {
                13 => {
                    let mut url = [0u8; 128];
                    let n = self.windows[idx].input_len;
                    let mut i = 0usize;
                    while i < n {
                        url[i] = self.windows[idx].input[i];
                        i += 1;
                    }
                    self.windows[idx].mode = 0;
                    if n > 0 {
                        self.browser_fetch(idx, &url[..n]);
                    }
                    true
                }
                27 => {
                    self.windows[idx].mode = 0;
                    true
                }
                8 => {
                    self.windows[idx].backspace_input();
                    true
                }
                _ if key >= 32 && key < 127 => {
                    self.windows[idx].append_input_byte(key as u8);
                    true
                }
                _ => false,
            };
        }
        match key {
            -1 => {
                let win = &mut self.windows[idx];
                if win.scroll > 0 {
                    win.scroll -= 1;
                }
                true
            }
            -2 => {
                let max = browser::page_line_count();
                let win = &mut self.windows[idx];
                if max == 0 || win.scroll + 1 < max {
                    win.scroll += 1;
                }
                true
            }
            -17 => {
                let win = &mut self.windows[idx];
                win.scroll = win.scroll.saturating_sub(10);
                true
            }
            -18 => {
                let max = browser::page_line_count();
                let win = &mut self.windows[idx];
                win.scroll += 10;
                if max > 0 && win.scroll >= max {
                    win.scroll = max - 1;
                }
                true
            }
            -16 => {
                // F8: edit URL.
                let mut url = [0u8; 128];
                let n = browser::copy_current_url(&mut url);
                let win = &mut self.windows[idx];
                if n > 0 {
                    win.set_input(&url[..n]);
                } else {
                    win.set_input(b"http://example.com/");
                }
                win.mode = 1;
                true
            }
            -15 => {
                // F7: reload.
                let mut url = [0u8; 256];
                let n = browser::copy_current_url(&mut url);
                if n > 0 {
                    self.browser_fetch(idx, &url[..n]);
                }
                true
            }
            _ => false,
        }
    }

    fn downloader_download(&mut self, idx: usize, url: &[u8]) {
        self.windows[idx].append_str(b"\nGET ");
        self.windows[idx].append_str(url);
        self.windows[idx].append_str(b"\n");
        self.draw();

        let (code, len) = browser::fetch_download(url);
        let mut path = [0u8; 64];
        let plen = build_download_path(url, &mut path);
        if code > 0 {
            let buf = browser::download_buffer();
            let ok = fs::write_file(&path[..plen], &buf[..len]);
            self.windows[idx].append_str(b"OK HTTP ");
            self.windows[idx].append_i32(code);
            self.windows[idx].append_str(b" - ");
            self.windows[idx].append_usize(len);
            self.windows[idx].append_str(b" bytes saved to ");
            self.windows[idx].append_str(&path[..plen]);
            self.windows[idx].append_str(b"\n");
            if !ok {
                self.windows[idx].append_str(b"ERROR: could not save (FS full?)\n");
            }
        } else {
            self.windows[idx].append_str(b"ERROR code ");
            self.windows[idx].append_i32(code);
            self.windows[idx].append_str(b"\n");
            if code == -109 {
                self.windows[idx].append_str(
                    b"HTTPS/TLS is not supported yet - try the http:// URL.\n");
            }
            if code == -103 {
                self.windows[idx].append_str(
                    b"No NIC: boot with -nic user,model=e1000 (make run does).\n");
            }
        }
        self.windows[idx].append_str(b"> ");
    }

    fn downloader_key(&mut self, idx: usize, key: i32) -> bool {
        match key {
            13 | -15 => {
                let mut url = [0u8; 128];
                let n = self.windows[idx].input_len;
                let mut i = 0usize;
                while i < n {
                    url[i] = self.windows[idx].input[i];
                    i += 1;
                }
                if n > 0 {
                    self.downloader_download(idx, &url[..n]);
                }
                true
            }
            8 => {
                self.windows[idx].backspace_input();
                true
            }
            _ if key >= 32 && key < 127 => {
                self.windows[idx].append_input_byte(key as u8);
                true
            }
            _ => false,
        }
    }

    fn js_key(&mut self, idx: usize, key: i32) -> bool {
        match key {
            -15 => {
                js::run_window(&mut self.windows[idx]);
                true
            }
            13 => {
                self.windows[idx].append_byte(b'\n');
                true
            }
            8 => {
                self.windows[idx].backspace();
                true
            }
            _ if key >= 32 && key < 127 => {
                self.windows[idx].append_byte(key as u8);
                true
            }
            _ => false,
        }
    }

    fn taskmgr_key(&mut self, idx: usize, key: i32) -> bool {
        match key {
            -1 => {
                let win = &mut self.windows[idx];
                if win.sel > 0 {
                    win.sel -= 1;
                }
                true
            }
            -2 => {
                let count = self.count;
                let win = &mut self.windows[idx];
                if count > 0 && win.sel + 1 < count {
                    win.sel += 1;
                }
                true
            }
            13 => {
                let sel = self.windows[idx].sel;
                if sel < self.count {
                    self.focused = sel;
                }
                true
            }
            -19 | -10 => {
                let sel = self.windows[idx].sel;
                if sel < self.count {
                    self.close_index(sel);
                }
                true
            }
            -15 => true, // F7 refresh: draw() rebuilds the snapshot
            _ => false,
        }
    }

    fn mc_key(&mut self, idx: usize, key: i32) -> bool {
        let mode = self.windows[idx].mode;
        match mode {
            0 => match key {
                -1 => {
                    let win = &mut self.windows[idx];
                    win.sel = if win.sel == 0 { 3 } else { win.sel - 1 };
                    true
                }
                -2 => {
                    let win = &mut self.windows[idx];
                    win.sel += 1;
                    if win.sel >= 4 {
                        win.sel = 0;
                    }
                    true
                }
                13 => {
                    let sel = self.windows[idx].sel;
                    match sel {
                        0 => {
                            mc::ensure_world();
                            let win = &mut self.windows[idx];
                            if win.px == 0 && win.py == 0 {
                                win.px = 12;
                                win.py = 7;
                            }
                            win.mode = 1;
                        }
                        1 => {
                            self.add_window(KIND_EXPLORER);
                            let eidx = self.focused;
                            self.windows[eidx].set_path(b"C:\\HORIZON");
                            self.windows[eidx].sel = 0;
                            sync_explorer_title(&mut self.windows[eidx]);
                        }
                        _ => {
                            self.windows[idx].mode = 2;
                        }
                    }
                    true
                }
                _ => false,
            },
            1 => {
                if key == 27 {
                    self.windows[idx].mode = 0;
                    true
                } else {
                    mc::handle_play_key(&mut self.windows[idx], key)
                }
            }
            _ => {
                if key == 27 || key == 13 || key == 8 {
                    self.windows[idx].mode = 0;
                    true
                } else {
                    false
                }
            }
        }
    }

    fn save_notepad(&mut self, idx: usize) {
        let mut path = [0u8; 64];
        let mut plen = self.windows[idx].path_len;
        let mut i = 0usize;
        if plen == 0 {
            let prefix = b"C:\\USERS\\PLAYER\\UNTITLED";
            while i < prefix.len() && plen < path.len() {
                path[plen] = prefix[i];
                plen += 1;
                i += 1;
            }
            let counter = self.windows[idx].misc;
            push_u16(&mut path, &mut plen, counter);
            let suffix = b".TXT";
            let mut t = 0usize;
            while t < suffix.len() && plen < path.len() {
                path[plen] = suffix[t];
                plen += 1;
                t += 1;
            }
            self.windows[idx].set_path(&path[..plen]);
            self.windows[idx].misc = self.windows[idx].misc.wrapping_add(1);
        } else {
            while i < plen && i < path.len() {
                path[i] = self.windows[idx].path[i];
                i += 1;
            }
        }
        let text_len = self.windows[idx].text_len;
        let ok = fs::write_file(&path[..plen], &self.windows[idx].text[..text_len]);
        let win = &mut self.windows[idx];
        win.clear_out();
        if ok {
            win.append_out_str(b"Saved: ");
            win.append_out_str(&path[..plen]);
        } else {
            win.append_out_str(b"Save ERROR (FS full?) for ");
            win.append_out_str(&path[..plen]);
        }
    }

    // -- input ----------------------------------------------------------------------

    pub fn handle_key(&mut self, key: i32) {
        if self.halted {
            return;
        }

        // Start menu is modal.
        if self.start_open {
            match key {
                9 => self.focus_next(),
                27 | -9 => self.start_open = false,
                -1 => self.start_up(),
                -2 => self.start_down(),
                13 => {
                    self.activate_start();
                    if self.halted {
                        return;
                    }
                }
                _ => {}
            }
            self.draw();
            return;
        }

        if key == -9 {
            // F1 opens the Start menu from anywhere.
            self.start_open = true;
            self.draw();
            return;
        }

        // Per-app handlers get first chance at the focused window.
        if self.count > 0 {
            let idx = self.focused;
            let kind = self.windows[idx].kind;
            let handled = match kind {
                KIND_EXPLORER => self.explorer_key(idx, key),
                KIND_BROWSER => self.browser_key(idx, key),
                KIND_DOWNLOADER => self.downloader_key(idx, key),
                KIND_JS => self.js_key(idx, key),
                KIND_TASKMGR => self.taskmgr_key(idx, key),
                KIND_DOOM => doom::handle_key(&mut self.windows[idx], key),
                KIND_MINECRAFT => self.mc_key(idx, key),
                KIND_NOTEPAD if key == -15 => {
                    self.save_notepad(idx);
                    true
                }
                _ => false,
            };
            if handled {
                self.draw();
                return;
            }
        }

        match key {
            9 => self.focus_next(),        // TAB
            27 => self.close_focused(),    // ESC
            -10 => self.close_focused(),   // F2
            -11 => {
                // F3: new window, cycling through all apps.
                let mut pick = self.created & 15;
                while pick >= ALL_KINDS.len() {
                    pick -= ALL_KINDS.len();
                }
                let kind = ALL_KINDS[pick];
                self.add_window(kind);
            }
            -12 => self.cycle_app(),       // F4
            -13 => self.shrink(),          // F5
            -14 => self.grow(),            // F6
            -1 => self.move_up(),
            -2 => self.move_down(),
            -3 => self.move_left(),
            -4 => self.move_right(),
            13 => {
                if self.count > 0 && self.windows[self.focused].kind == KIND_TERMINAL {
                    self.exec_terminal();
                    if self.halted {
                        return;
                    }
                } else if self.count > 0 && self.windows[self.focused].is_textual() {
                    self.windows[self.focused].append_byte(b'\n');
                }
            }
            8 => {
                if self.count > 0 && self.windows[self.focused].is_textual() {
                    self.windows[self.focused].backspace();
                }
            }
            _ => {
                if key >= 32 && key < 127 && self.count > 0 {
                    let b = key as u8;
                    if self.windows[self.focused].is_textual() {
                        self.windows[self.focused].append_byte(b);
                    }
                }
            }
        }
        self.draw();
    }

    /// PS/2 mouse event from the C driver (deltas + button state).
    pub fn handle_mouse(&mut self, dx: i32, dy: i32, buttons: i32) {
        if self.halted {
            return;
        }
        self.mouse_acc_x += dx;
        let step_x = self.mouse_acc_x / 4;
        self.mouse_acc_x -= step_x * 4;
        self.mouse_x = (self.mouse_x + step_x).clamp(0, vga::COLS as i32 - 1);

        self.mouse_acc_y += dy;
        let step_y = self.mouse_acc_y / 4;
        self.mouse_acc_y -= step_y * 4;
        self.mouse_y = (self.mouse_y + step_y).clamp(0, vga::ROWS as i32 - 1);

        let pressed = buttons & 1 != 0 && self.mouse_btn & 1 == 0;
        let released = buttons & 1 == 0 && self.mouse_btn & 1 != 0;
        self.mouse_btn = buttons;
        if pressed {
            self.mouse_press();
        }
        if released {
            self.drag_idx = -1;
        }
        if self.drag_idx >= 0 {
            let idx = self.drag_idx as usize;
            if idx < self.count {
                let win = &mut self.windows[idx];
                let max_x = (vga::COLS - win.w) as i32;
                let max_y = (TASKBAR_Y - win.h) as i32;
                win.x = (self.mouse_x - self.drag_off_x).clamp(0, max_x.max(0)) as usize;
                win.y = (self.mouse_y - self.drag_off_y).clamp(0, max_y.max(0)) as usize;
            } else {
                self.drag_idx = -1;
            }
        }
        self.draw();
    }

    fn mouse_press(&mut self) {
        let mx = self.mouse_x;
        let my = self.mouse_y;
        // Taskbar clicks.
        if my == TASKBAR_Y as i32 {
            if mx < 10 {
                self.start_open = !self.start_open;
                return;
            }
            let mut bx: i32 = 11;
            let mut i = 0usize;
            while i < self.count {
                if mx >= bx && mx < bx + 13 {
                    self.focused = i;
                    return;
                }
                bx += 13;
                i += 1;
            }
            return;
        }
        if my > TASKBAR_Y as i32 {
            return;
        }
        // Topmost window first: focused window is drawn last (on top),
        // then the others in reverse order.
        let mut pass = 0u8;
        while pass < 2 {
            let mut n = 0usize;
            while n < self.count {
                let idx = if pass == 0 {
                    self.focused
                } else {
                    self.count - 1 - n
                };
                if pass == 1 && idx == self.focused {
                    n += 1;
                    continue;
                }
                let win = &self.windows[idx];
                let (wx, wy, ww, wh) = (
                    win.x as i32,
                    win.y as i32,
                    win.w as i32,
                    win.h as i32,
                );
                if mx >= wx && mx < wx + ww && my >= wy && my < wy + wh {
                    self.focused = idx;
                    if my == wy + 1 {
                        // Title bar: start dragging.
                        self.drag_idx = idx as i32;
                        self.drag_off_x = mx - wx;
                        self.drag_off_y = my - wy;
                    }
                    return;
                }
                n += 1;
            }
            pass += 1;
        }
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

    fn update_aux_windows(&mut self) {
        let mut i = 0usize;
        while i < self.count {
            match self.windows[i].kind {
                KIND_TASKMGR => self.refresh_task_manager(i),
                KIND_EXPLORER => {
                    let count = fs::count_dir(self.windows[i].path_slice());
                    if count == 0 {
                        self.windows[i].sel = 0;
                    } else if self.windows[i].sel >= count {
                        self.windows[i].sel = count - 1;
                    }
                }
                _ => {}
            }
            i += 1;
        }
    }

    fn refresh_task_manager(&mut self, idx: usize) {
        // Copy everything needed first (avoids holding two refs into
        // the windows array at the same time).
        let count = self.count;
        let focused = self.focused;
        let ticks = self.last_ticks;
        let (h, m, s) = (self.clock_h, self.clock_m, self.clock_s);
        let net_state = net::state();
        let files = fs::total_files();
        let mut titles = [[0u8; 28]; MAX_WINDOWS];
        let mut title_lens = [0usize; MAX_WINDOWS];
        let mut j = 0usize;
        while j < count {
            let src = &self.windows[j].title;
            let mut t = 0usize;
            while t < self.windows[j].title_len && t < 28 {
                titles[j][t] = src[t];
                t += 1;
            }
            title_lens[j] = t;
            j += 1;
        }
        let sel_now = self.windows[idx].sel;
        let sel = if count == 0 {
            0
        } else if sel_now >= count {
            count - 1
        } else {
            sel_now
        };

        let win = &mut self.windows[idx];
        win.sel = sel;
        win.clear_text();
        win.append_str(b"WinFromRust Task Manager\n\n");
        win.append_str(b"CPU: kernel idle loop (hlt)\n");
        win.append_str(b"Ticks: ");
        win.append_usize(ticks as usize);
        win.append_str(b"   Uptime: ");
        win.append_byte(tens_digit(h));
        win.append_byte(ones_digit(h));
        win.append_byte(b':');
        win.append_byte(tens_digit(m));
        win.append_byte(ones_digit(m));
        win.append_byte(b':');
        win.append_byte(tens_digit(s));
        win.append_byte(ones_digit(s));
        win.append_str(b"\n");
        if net_state & net::NET_UP != 0 {
            win.append_str(b"Network: UP (e1000 10.0.2.15)");
            if net_state & net::NET_GATEWAY_KNOWN != 0 {
                win.append_str(b" gateway OK");
            }
            if net_state & net::NET_DNS_OK != 0 {
                win.append_str(b" DNS OK");
            }
            win.append_str(b"\n");
        } else {
            win.append_str(b"Network: DOWN (no e1000 NIC)\n");
        }
        win.append_str(b"RAMFS files: ");
        win.append_usize(files);
        win.append_str(b"   Windows: ");
        win.append_usize(count);
        win.append_str(b"\n\n");
        win.append_str(b"Tasks (Up/Dn select, ENTER focus, Del/F2 end):\n");
        let mut row = 0usize;
        while row < count {
            if row == sel {
                win.append_str(b"> ");
            } else {
                win.append_str(b"  ");
            }
            win.append_usize(row + 1);
            win.append_str(b". ");
            win.append_str(&titles[row][..title_lens[row]]);
            if row == focused {
                win.append_str(b"  [focused]");
            }
            win.append_str(b"  [Running]\n");
            row += 1;
        }
    }

    pub fn draw(&mut self) {
        if self.halted {
            self.draw_shutdown();
            return;
        }
        self.update_aux_windows();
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
        // Mouse cursor last so it is always visible.
        vga::put_char(
            self.mouse_x as usize,
            self.mouse_y as usize,
            0xDB,
            0xF0,
        );
    }

    fn draw_icons(&self) {
        vga::text(1, 1, b"[PC]", vga::ATTR_DESKTOP);
        vga::text(1, 2, b"Computer", vga::ATTR_DESKTOP);
        vga::text(1, 4, b"[>_]", vga::ATTR_DESKTOP);
        vga::text(1, 5, b"Terminal", vga::ATTR_DESKTOP);
        vga::text(1, 7, b"[Doc]", vga::ATTR_DESKTOP);
        vga::text(1, 8, b"Notepad", vga::ATTR_DESKTOP);
        vga::text(1, 10, b"[WWW]", vga::ATTR_DESKTOP);
        vga::text(1, 11, b"Browser", vga::ATTR_DESKTOP);
        vga::text(1, 13, b"[Dir]", vga::ATTR_DESKTOP);
        vga::text(1, 14, b"Explorer", vga::ATTR_DESKTOP);
        vga::text(1, 16, b"[JS]", vga::ATTR_DESKTOP);
        vga::text(1, 17, b"JS Console", vga::ATTR_DESKTOP);
        vga::text(1, 19, b"[DOOM]", vga::ATTR_DESKTOP);
        vga::text(1, 20, b"DOOM Game", vga::ATTR_DESKTOP);
        vga::text(57, 1, b"WinFromRust OS", vga::ATTR_DESKTOP);
        vga::text(57, 2, b"0.2.0 - from scratch", vga::ATTR_DESKTOP);
    }

    fn draw_start(&self) {
        let y = TASKBAR_Y - 15;
        vga::draw_box(0, y, 28, 15, vga::ATTR_TASKBAR, vga::ATTR_TITLE_FOCUSED, b"Start");
        let mut i: usize = 0;
        while i < START_COUNT {
            let attr = if i == self.start_sel {
                vga::ATTR_MENU_SELECTED
            } else {
                vga::ATTR_TASKBAR
            };
            if i == self.start_sel {
                vga::fill_rect(1, y + 2 + i, 26, 1, b' ', attr);
            }
            vga::text_clipped(2, y + 2 + i, 27, START_ITEMS[i], attr);
            i += 1;
        }
    }

    fn draw_taskbar(&self) {
        vga::fill_rect(0, TASKBAR_Y, vga::COLS, 2, b' ', vga::ATTR_TASKBAR);

        // Start button with a little flag glyph.
        vga::fill_rect(0, TASKBAR_Y, 10, 1, b' ', vga::ATTR_START_BUTTON);
        vga::put_char(1, TASKBAR_Y, 0xDB, 0x44);
        vga::put_char(2, TASKBAR_Y, 0xDB, 0x52);
        vga::text(4, TASKBAR_Y, b"Start", vga::ATTR_START_BUTTON);

        // One button per open window.
        let mut bx: usize = 11;
        let mut i: usize = 0;
        while i < self.count {
            if bx + 13 > 62 {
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

        // System tray: network indicator, then the clock at the right.
        let net_up = net::state() & net::NET_UP != 0;
        if net_up {
            vga::text_clipped(62, TASKBAR_Y, 67, b"[LAN]", vga::ATTR_BUTTON_PRESSED);
        } else {
            vga::text_clipped(62, TASKBAR_Y, 67, b"-----", vga::ATTR_TASKBAR);
        }
        self.draw_two_digits(68, TASKBAR_Y, self.clock_h);
        vga::put_char(70, TASKBAR_Y, b':', vga::ATTR_TASKBAR);
        self.draw_two_digits(71, TASKBAR_Y, self.clock_m);
        vga::put_char(73, TASKBAR_Y, b':', vga::ATTR_TASKBAR);
        self.draw_two_digits(74, TASKBAR_Y, self.clock_s);
        vga::put_char(76, TASKBAR_Y, b')', vga::ATTR_TASKBAR);
        vga::put_char(75, TASKBAR_Y, b'(', vga::ATTR_TASKBAR);

        vga::text(
            1,
            TASKBAR_Y + 1,
            b"TAB focus | Arrows | F1 Start | F2 Close | F7 Run | PgUp/Dn scroll",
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

fn sync_explorer_title(win: &mut Window) {
    let mut buf = [0u8; 28];
    let mut n = 0usize;
    let prefix = b"Explorer - ";
    let mut t = 0usize;
    while t < prefix.len() && n < buf.len() {
        buf[n] = prefix[t];
        n += 1;
        t += 1;
    }
    let path = win.path_slice();
    let mut i = 0usize;
    while i < path.len() && n < buf.len() {
        buf[n] = path[i];
        n += 1;
        i += 1;
    }
    win.set_title(&buf[..n]);
}

fn push_u16(buf: &mut [u8], len: &mut usize, mut v: u16) {
    let mut digits = [0u8; 6];
    let mut n = 0usize;
    if v == 0 {
        if *len < buf.len() {
            buf[*len] = b'0';
            *len += 1;
        }
        return;
    }
    while v > 0 && n < digits.len() {
        digits[n] = b'0' + (v % 10) as u8;
        v /= 10;
        n += 1;
    }
    while n > 0 {
        n -= 1;
        if *len < buf.len() {
            buf[*len] = digits[n];
            *len += 1;
        }
    }
}

/// "C:\DOWNLOADS\<basename of url path>" (sanitised, <= 48 bytes).
fn build_download_path(url: &[u8], out: &mut [u8]) -> usize {
    let mut n = 0usize;
    let prefix = b"C:\\DOWNLOADS\\";
    let mut t = 0usize;
    while t < prefix.len() && n < out.len() {
        out[n] = prefix[t];
        n += 1;
        t += 1;
    }
    let mut end = url.len();
    let mut i = 0usize;
    while i < url.len() {
        if url[i] == b'?' {
            end = i;
            break;
        }
        i += 1;
    }
    let mut start = end;
    let mut j = 0usize;
    while j < end {
        if url[j] == b'/' {
            start = j + 1;
        }
        j += 1;
    }
    if start >= end {
        let fallback = b"index.html";
        let mut k = 0usize;
        while k < fallback.len() && n < 48 && n < out.len() {
            out[n] = fallback[k];
            n += 1;
            k += 1;
        }
        return n;
    }
    let mut k = start;
    while k < end && n < 48 && n < out.len() {
        let mut b = url[k];
        let ok = (b >= b'a' && b <= b'z')
            || (b >= b'A' && b <= b'Z')
            || (b >= b'0' && b <= b'9')
            || b == b'.'
            || b == b'_'
            || b == b'-';
        if !ok {
            b = b'_';
        }
        out[n] = b;
        n += 1;
        k += 1;
    }
    n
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
    s.len() >= prefix.len() && eq_bytes(&s[..prefix.len()], prefix)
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
